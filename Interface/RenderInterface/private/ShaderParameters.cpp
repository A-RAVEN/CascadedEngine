#include <CRenderBackend.h>
#include <ShaderBindings.h>
#include <charconv>
#include <ShaderStruct.h>
#include <ShaderLayoutContract.h>
#include <ShaderResourceValidation.h>
#include <algorithm>
#include <map>

namespace graphics_backend
{
    namespace tl = ShaderCompilerSlang::target_layout;

    castl::shared_ptr<ShaderStruct> CRenderBackend::CreateDeclaredShaderStruct(cacore::NameHash const& qualifiedType,
        cacore::NameHash const& module, cacore::NameHash const& path, void const* declaration, uint64_t size)
    {
        auto* mounts = dynamic_cast<IShaderLibraryMounts*>(this);
        auto ref = ShaderReference::Parse(qualifiedType.Get());
        if (!mounts || ref.entry.empty() || module.Get().empty() || path.Get().empty() || !size || !declaration)
            throw std::invalid_argument("Incomplete shader declaration");
        auto layout = mounts->ResolveShaderLayout(ref.library, ref.entry, module.c_str(), path.c_str());
        if (!layout)
        {
            auto const formatVersion = mounts->MountedLibraryFormatVersion(ref.library);
            if (IShaderLibraryMounts::IsLegacyFormatVersion(formatVersion))
                throw std::invalid_argument(ref.Qualify(ref.entry) + " (" + std::string(module.Get()) + ":" +
                    std::string(path.Get()) + ") cannot use strongly-typed layout binding on legacy shader library format " +
                    formatVersion + " (missing target_layout / texture return types). "
                    "Reimport shader sources to shLib-v4 and regenerate shader parameters.");
            throw std::invalid_argument(ref.Qualify(ref.entry) + " missing shader library or layout");
        }
        auto outer = layout.Root().parent;
        if (outer == tl::missing || layout.layout->nodes.at(outer).parent != tl::missing)
            throw std::invalid_argument("Expected a top-level shader block");
        auto logical = tl::Describe(*layout.layout, outer).logical;
        if (logical.size() != size || std::memcmp(logical.data(), declaration, logical.size()))
            throw std::invalid_argument(ref.Qualify(layout.module) + ":" + layout.Root().path +
                " shader declaration mismatch. Regenerate shader parameters.");
        return mounts->CreateShaderStructAt(layout);
    }

    void ShaderStruct::ValidateComplete() const
    {
        if (!parameters_) throw std::invalid_argument("Missing shader layout. Reimport the shader library.");
        ValidateShaderBindingElements(*parameters_);
    }

    void ShaderStruct::WriteLogical(cacore::NameHash const& path, cacore::NameHash const& scalar,
        void const* data, uint64_t size)
    {
        RequireMutable();
        if (!parameters_) throw std::invalid_argument("Missing shader layout. Reimport the shader library.");
        parameters_->Field(path.Get()).WriteLogical(scalar.Get(), data, size);
    }

    uint64_t ShaderStruct::ReadLogical(cacore::NameHash const& path, cacore::NameHash const& scalar,
        uint32_t component) const
    {
        if (!parameters_) throw std::invalid_argument("Missing shader layout. Reimport the shader library.");
        return parameters_->Field(path.Get()).ReadLogical(scalar.Get(), component);
    }

    castl::shared_ptr<ShaderStruct> ShaderStruct::Snapshot() const
    {
        // A child may occur in several array elements and in both reflection
        // representations. Preserve that identity within this capture only.
        std::map<ShaderStruct const*, castl::shared_ptr<ShaderStruct>> copies;
        auto clone = [&](auto&& self, ShaderStruct const& source) -> castl::shared_ptr<ShaderStruct> {
            auto [it, inserted] = copies.try_emplace(&source);
            if (!inserted)
            {
                if (!it->second) throw std::invalid_argument("Cyclic shader block reference");
                return it->second;
            }
            ShaderChildSnapshot capture = [&](castl::shared_ptr<ShaderStruct> const& child) {
                if (!child || child->IsFrozen()) return child;
                return self(self, *child);
            };
            auto result = source.CloneBlock(capture);
            result->device_ = source.device_;
            result->library_ = source.library_;
            result->version_ = source.version_;
            if (source.parameters_) result->parameters_ = source.parameters_->Snapshot(capture);
            result->frozen_ = true;
            it->second = result;
            return result;
        };
        return clone(clone, *this);
    }

    ShaderParameters::Storage::Storage(Node const& root)
    {
        bytes.resize(root.size);
        ranges.reserve(root.ranges.size());
        for (auto const& r : root.ranges) ranges.emplace_back(r.count);
    }

    ShaderParameters::ShaderParameters(void const* owner, ShaderLayoutRef layout, bool supportsVolumeViews)
        : ShaderParameters(owner, std::move(layout), supportsVolumeViews, supportsVolumeViews)
    {
    }

    ShaderParameters::ShaderParameters(void const* owner, ShaderLayoutRef layout,
        bool supportsVolumeViews, bool supportsSlicedVolumeUAVViews)
        : owner_(owner), supportsVolumeViews_(supportsVolumeViews),
          supportsSlicedVolumeUAVViews_(supportsSlicedVolumeUAVViews),
          layout_(std::move(layout)), storage_(layout_.Root()), children_(layout_.layout->nodes.size())
    {
        auto const& nodes = layout_.layout->nodes;
        for (size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].parent != tl::missing) children_.at(nodes[i].parent).push_back(i);
    }

    std::unique_ptr<ShaderParameters> ShaderParameters::Snapshot(ShaderChildSnapshot const& capture) const
    {
        auto result = std::make_unique<ShaderParameters>(owner_, layout_, supportsVolumeViews_, supportsSlicedVolumeUAVViews_);
        // Copy every storage origin before refreshing any embedded ordinary
        // data. Calling Bytes() on the source would mutate the caller's cache.
        auto copyStorage = [&](auto&& self, Storage const& src, Storage& dst) -> void {
            dst = src;
            for (auto& range : dst.ranges)
                for (auto& slot : range)
                    if (auto child = std::get_if<std::shared_ptr<Storage>>(&slot.value))
                    {
                        auto copy = std::make_shared<Storage>(layout_.layout->nodes.at(children_.at(slot.node).at(0)));
                        self(self, **child, *copy);
                        *child = std::move(copy);
                    }
            for (auto const& link : links_)
                if (link.store == &src)
                {
                    auto block = capture(link.block);
                    auto bytes = block->Parameters()->Root().Bytes();
                    if (link.offset > dst.bytes.size() || bytes.size() > dst.bytes.size() - link.offset)
                        throw std::invalid_argument("Linked shader data outside parent storage");
                    if (!bytes.empty()) std::memcpy(dst.bytes.data() + link.offset, bytes.data(), bytes.size());
                    result->links_.push_back({&dst, link.node, link.offset, link.index, std::move(block)});
                }
        };
        copyStorage(copyStorage, storage_, result->storage_);

        // Descend normally creates missing CB/PB storage on first use.
        // Complete that work before sharing the snapshot between readers.
        auto prepare = [&](auto&& self, Cursor const& cursor) -> void {
            auto const& n = cursor.Type();
            if (cursor.object != result.get() || n.ranges.empty()) return;
            if (n.kind == "array")
            {
                for (Number i = 0; i < n.length; ++i) self(self, cursor.Element(i));
            }
            else if (n.kind == "struct")
            {
                auto const& fields = children_.at(cursor.node);
                for (size_t i = 0; i < fields.size(); ++i)
                    if (!layout_.layout->nodes.at(fields[i]).ranges.empty()) self(self, cursor.FieldAt(i));
            }
        };
        prepare(prepare, result->Root());
        result->frozen_ = true;
        return result;
    }

    void ShaderParameters::RequireMutable() const
    {
        if (frozen_) throw std::invalid_argument("Cannot modify a shader snapshot");
    }

    ShaderParameters::Cursor::Cursor(ShaderParameters* object, Storage* store, Number node,
        Number offset, Number range, Number index)
        : object(object), store(store), node(node), offset(offset), range(range), index(index), revision(object->revision_)
    {
        if (offset > store->bytes.size() || Type().size > store->bytes.size() - offset)
            Fail("value outside ordinary data");
        if (!Type().ranges.empty() && (range >= store->ranges.size() ||
            Type().ranges.size() > store->ranges.size() - range)) Fail("binding range outside parent");
    }

    ShaderParameters::Node const& ShaderParameters::Cursor::Type() const
    {
        if (revision != object->revision_ && node != object->layout_.node)
            throw std::invalid_argument(object->layout_.layout->nodes.at(node).path + " cursor invalidated by SetStruct");
        return object->layout_.layout->nodes.at(node);
    }

    ShaderLayoutRef ShaderParameters::Cursor::Layout() const
    {
        Type(); // Check the cursor revision before exposing its coordinate.
        auto result = object->layout_;
        result.node = node;
        return result;
    }

    void ShaderParameters::Cursor::Fail(std::string const& reason) const
    {
        throw std::invalid_argument(object->layout_.library + "::" + object->layout_.module +
            ":" + Type().path + " " + reason);
    }

    ShaderParameters::Slot& ShaderParameters::Cursor::Resource() const
    {
        if (Type().ranges.empty() || range >= store->ranges.size() || index >= store->ranges[range].size())
            Fail("resource index out of bounds");
        return store->ranges[range][index];
    }

    ShaderParameters::Cursor ShaderParameters::Cursor::Descend() const
    {
        if (Type().kind != "constantBuffer" && Type().kind != "parameterBlock") return *this;
        auto child = object->children_.at(node).at(0);
        auto& slot = Resource();
        if (!slot.value.index())
        {
            object->RequireMutable();
            slot.value = std::make_shared<Storage>(object->layout_.layout->nodes.at(child));
            slot.node = node;
        }
        return {object, std::get<std::shared_ptr<Storage>>(slot.value).get(), child, 0, 0, 0};
    }

    ShaderParameters::Cursor ShaderParameters::Cursor::Next(Number child, Number byteOffset, Number firstRange, Number element) const
    {
        auto next = Cursor(object, store, child, byteOffset, firstRange, element).Descend();
        next.pinned = pinned;
        return next;
    }

    ShaderParameters::Cursor ShaderParameters::Cursor::Field(std::string_view name) const
    {
        if (Type().kind != "struct") Fail("expected struct before " + std::string(name));
        auto const& fields = object->children_.at(node);
        for (size_t i = 0; i < fields.size(); ++i)
            if (object->layout_.layout->nodes[fields[i]].name == name) return FieldAt(i);
        Fail("unknown field " + std::string(name));
    }

    ShaderParameters::Cursor ShaderParameters::Cursor::FieldAt(size_t ordinal) const
    {
        if (Type().kind != "struct") Fail("expected struct");
        for (auto const& link : object->links_)
            if (link.store == store && link.node == node && link.index == index)
            {
                auto root = link.block->Parameters()->Root();
                root.pinned = link.block;
                return root.FieldAt(ordinal);
            }
        auto id = object->children_.at(node).at(ordinal);
        auto const& child = object->layout_.layout->nodes[id];
        Number delta = 0;
        for (auto const& o : child.offsets) if (o.category == "byte") delta = o.index;
        if (delta > tl::missing - offset || child.fieldRange > tl::missing - range)
            Fail("field coordinate overflow");
        return Next(id, offset + delta, range + child.fieldRange, index);
    }

    ShaderParameters::Cursor ShaderParameters::Cursor::Element(Number i) const
    {
        auto const& n = Type();
        if (n.kind != "array" || !n.length || i >= n.length) Fail("invalid array index " + std::to_string(i));
        auto step = n.elementStride == tl::missing ? 0 : n.elementStride;
        if ((step && i > (tl::missing - offset) / step) || index > (tl::missing - i) / n.length)
            Fail("array coordinate overflow");
        return Next(object->children_[node].at(0), offset + i * step, range, index * n.length + i);
    }

    ShaderParameters::Cursor ShaderParameters::Field(std::string_view name, Number index)
    {
        // #0:materials/2/0:albedo resolves by ordinal. Verify each label so
        // managed resource credentials and dynamic setters share one identity.
        if (name.starts_with("#"))
        {
            auto c = Root();
            if (index) c.Fail("unexpected trailing subscript");
            do
            {
                name.remove_prefix(1);
                Number ordinal = 0;
                auto end = name.data() + name.size();
                auto [next, error] = std::from_chars(name.data(), end, ordinal);
                if (error != std::errc{}) c.Fail("invalid shader coordinate");
                if (c.Type().kind == "array") c = c.Element(ordinal);
                else
                {
                    auto const& fields = c.object->children_.at(c.node);
                    if (ordinal >= fields.size() || next == end || *next++ != ':') c.Fail("invalid shader field");
                    auto const& label = c.object->layout_.layout->nodes.at(fields[ordinal]).name;
                    if (!std::string_view(next, end - next).starts_with(label)) c.Fail("shader field label mismatch");
                    next += label.size();
                    c = c.FieldAt(ordinal);
                }
                if (next != end && *next != '/') c.Fail("invalid shader coordinate");
                name.remove_prefix(next - name.data());
            } while (!name.empty());
            return c;
        }
        auto c = Root().Field(name);
        if (c.Type().kind == "array") return c.Element(index);
        if (index) c.Fail("not an array");
        return c;
    }

    std::pair<tl::Number, tl::Number> ShaderParameters::Cursor::Component(std::string_view scalar, Number component) const
    {
        auto const& n = Type();
        const Number width = scalar == "bool" || scalar == "float32" || scalar == "int32" || scalar == "uint32" ? 4 :
            scalar == "float16" || scalar == "int16" || scalar == "uint16" ? 2 :
            scalar == "float64" || scalar == "int64" || scalar == "uint64" ? 8 :
            scalar == "int8" || scalar == "uint8" ? 1 : 0;
        if (n.scalar != scalar || !width || (n.kind != "scalar" && n.kind != "vector" && n.kind != "matrix") ||
            !n.columns || !n.rows || n.columns > 4 || n.rows > 4 || component >= n.rows * n.columns)
            Fail("invalid logical component for " + std::string(scalar));
        auto byte = component * width;
        if (n.kind == "matrix")
        {
            auto row = component / n.columns, col = component % n.columns;
            if (n.major == "column") std::swap(row, col);
            if (!n.matrixStride || n.matrixStride > n.size || row > n.size / n.matrixStride)
                Fail("invalid matrix stride");
            byte = row * n.matrixStride + col * width;
        }
        if (byte > n.size || width > n.size - byte) Fail("component outside ordinary data");
        return {offset + byte, width};
    }

    void ShaderParameters::Cursor::WriteLogical(std::string_view scalar, void const* data, Number size) const
    {
        object->RequireMutable();
        auto width = Component(scalar, 0).second;
        auto count = Type().rows * Type().columns;
        if (!data || size != count * width) Fail("invalid logical value size");
        // Validate the entire destination before changing a component.
        std::array<Number, 16> positions;
        for (Number i = 0; i < count; ++i) positions[i] = Component(scalar, i).first;
        for (Number i = 0; i < count; ++i)
            std::memcpy(store->bytes.data() + positions[i], static_cast<unsigned char const*>(data) + width * i, width);
    }

    tl::Number ShaderParameters::Cursor::ReadLogical(std::string_view scalar, Number index) const
    {
        auto [byte, width] = Component(scalar, index);
        Number bits = 0;
        std::memcpy(&bits, store->bytes.data() + byte, width);
        return bits;
    }

    void ShaderParameters::Cursor::Check(ShaderValueType type, size_t size) const
    {
        auto const& n = Type();
        if (n.kind != (type.columns == 1 ? "scalar" : "vector") || n.scalar != type.scalar ||
            type.columns != n.columns || size != n.size)
            Fail("expected " + n.scalar + " x" + std::to_string(n.columns) + ", received " +
                std::string(type.scalar) + " x" + std::to_string(type.columns));
    }

    void ShaderParameters::Cursor::Write(ShaderValueType type, void const* data, size_t size) const
    {
        object->RequireMutable();
        Check(type, size);
        std::memcpy(store->bytes.data() + offset, data, size);
    }

    std::span<unsigned char const> ShaderParameters::Cursor::Bytes() const
    {
        auto size = Type().size;
        if (object->frozen_) return std::span<unsigned char const>(store->bytes).subspan(offset, size);
        // Materialize by-value children at their parent offsets. CB/PB children
        // have separate storage and are only refreshed at their own origins.
        for (auto const& link : object->links_)
            if (link.store == store)
            {
                auto data = link.block->Parameters()->Root().Bytes();
                if (!data.empty()) std::memcpy(store->bytes.data() + link.offset, data.data(), data.size());
            }
        return std::span<unsigned char const>(store->bytes).subspan(offset, size);
    }

    void ShaderParameters::Cursor::SetBuffer(BufferHandle const& buffer) const
    {
        object->RequireMutable();
        Type();
        ValidateShaderBuffer(object->owner_, object->layout_, node, buffer, nullptr);
        auto& slot = Resource();
        slot.value = buffer;
        slot.node = node;
    }

    void ShaderParameters::Cursor::SetImage(ImageHandle const& image, GPUTextureView const& view) const
    {
        object->RequireMutable();
        ValidateShaderImage(object->owner_, Type(), image, view, nullptr,
            object->supportsVolumeViews_, object->supportsSlicedVolumeUAVViews_);
        auto& slot = Resource();
        slot.value = ImageBinding{image, view};
        slot.node = node;
    }

    void ShaderParameters::Cursor::SetSampler(TextureSamplerDescriptor const& sampler) const
    {
        object->RequireMutable();
        if (Type().kind != "sampler") Fail("not a sampler");
        auto& slot = Resource();
        slot.value = sampler;
        slot.node = node;
    }

    bool ShaderParameters::Cursor::Assigned() const { return Resource().value.index() != 0; }
    BufferHandle const& ShaderParameters::Cursor::Buffer() const { return std::get<BufferHandle>(Resource().value); }
    ImageHandle const& ShaderParameters::Cursor::Image() const { return std::get<ImageBinding>(Resource().value).image; }
    GPUTextureView const& ShaderParameters::Cursor::View() const { return std::get<ImageBinding>(Resource().value).view; }
    TextureSamplerDescriptor const& ShaderParameters::Cursor::Sampler() const { return std::get<TextureSamplerDescriptor>(Resource().value); }

    void ShaderParameters::SetChild(Cursor const& dest, std::shared_ptr<ShaderStruct> const& block)
    {
        RequireMutable();
        auto const& type = dest.Type();
        for (auto& entry : links_)
            if (entry.store == dest.store && entry.node == dest.node && entry.index == dest.index)
            {
                entry.block = block;
                ++revision_;
                return;
            }

        // A linked struct shadows exactly this array element's direct slots.
        // Check every range before changing any of them.
        for (size_t i = 0; i < type.ranges.size(); ++i)
        {
            auto count = type.ranges[i].count;
            auto size = dest.store->ranges.at(dest.range + i).size();
            if (!count || dest.index >= size / count) dest.Fail("invalid child range");
        }
        links_.push_back({dest.store, dest.node, dest.offset, dest.index, block});
        ++revision_;
        for (size_t i = 0; i < type.ranges.size(); ++i)
        {
            auto count = type.ranges[i].count;
            auto& slots = dest.store->ranges[dest.range + i];
            for (Number j = 0; j < count; ++j) slots[dest.index * count + j] = Slot{};
        }
    }

    void ShaderParameters::ValidateResources(GPUGraph const& graph) const
    {
        auto walk = [&](auto&& self, Storage const& storage) -> void {
            for (auto const& range : storage.ranges)
                for (auto const& slot : range)
                {
                    if (slot.node == tl::missing) continue;
                    auto const& n = layout_.layout->nodes.at(slot.node);
                    if (auto b = std::get_if<BufferHandle>(&slot.value))
                        ValidateShaderBuffer(owner_, layout_, slot.node, *b, &graph);
                    else if (auto image = std::get_if<ImageBinding>(&slot.value))
                        ValidateShaderImage(owner_, n, image->image, image->view, &graph,
                            supportsVolumeViews_, supportsSlicedVolumeUAVViews_);
                    else if (auto child = std::get_if<std::shared_ptr<Storage>>(&slot.value))
                        self(self, **child);
                }
        };
        walk(walk, storage_);
        for (auto const& link : links_) link.block->Parameters()->ValidateResources(graph);
    }

    void ShaderParameters::CheckUse(ShaderLayoutRef const& usage) const
    {
        if (!usage || usage.generation != layout_.generation)
            throw std::invalid_argument(layout_.library + "::" + layout_.module + ": stale or foreign layout");
        if (layout_.layout == usage.layout && layout_.node == usage.node) return;
        auto a = tl::Describe(*layout_.layout, layout_.node);
        auto b = tl::Describe(*usage.layout, usage.node);
        if (a.logical != b.logical || a.physical != b.physical)
            throw std::invalid_argument(layout_.library + "::" + layout_.module + ": incompatible use " + usage.Root().path);

        // The equal structural streams above establish one-to-one node
        // coordinates. Reusing a block at another slot must also preserve
        // nominal record types, including records nested inside an element.
        auto const& nodes = layout_.layout->nodes;
        auto buffer = tl::missing;
        for (auto i = layout_.node; i < nodes.size(); ++i)
        {
            auto const& n = nodes[i];
            if (i != layout_.node && (n.parent == tl::missing || n.parent < layout_.node)) break;
            if (n.parent < buffer) buffer = tl::missing;
            if (n.resource == "structuredBuffer") buffer = i;
            if (buffer != tl::missing && n.kind == "struct" &&
                n.typeName != usage.layout->nodes.at(usage.node + (i - layout_.node)).typeName)
                throw std::invalid_argument(n.path + ": incompatible shader buffer element type");
        }
    }
}
