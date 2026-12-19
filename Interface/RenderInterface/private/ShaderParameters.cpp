#include <ShaderStruct.h>
#include <ShaderLayoutContract.h>
#include <ShaderResourceValidation.h>
#include <algorithm>

namespace graphics_backend
{
    namespace tl = ShaderCompilerSlang::target_layout;

    ShaderParameters::Storage::Storage(Node const& root)
    {
        bytes.resize(root.size);
        ranges.reserve(root.ranges.size());
        for (auto const& r : root.ranges) ranges.emplace_back(r.count);
    }

    ShaderParameters::ShaderParameters(void const* owner, ShaderLayoutRef layout)
        : owner_(owner), layout_(std::move(layout)), storage_(layout_.Root()), children_(layout_.layout->nodes.size())
    {
        auto const& nodes = layout_.layout->nodes;
        for (size_t i = 0; i < nodes.size(); ++i)
            if (nodes[i].parent != tl::missing) children_.at(nodes[i].parent).push_back(i);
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
        auto c = Root().Field(name);
        if (c.Type().kind == "array") return c.Element(index);
        if (index) c.Fail("not an array");
        return c;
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
        Check(type, size);
        std::memcpy(store->bytes.data() + offset, data, size);
    }

    std::span<unsigned char const> ShaderParameters::Cursor::Bytes() const
    {
        auto size = Type().size;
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
        ValidateShaderBuffer(object->owner_, Type(), buffer, nullptr);
        auto& slot = Resource();
        slot.value = buffer;
        slot.node = node;
    }

    void ShaderParameters::Cursor::SetImage(ImageHandle const& image, GPUTextureView const& view) const
    {
        ValidateShaderImage(object->owner_, Type(), image, view, nullptr);
        auto& slot = Resource();
        slot.value = ImageBinding{image, view};
        slot.node = node;
    }

    void ShaderParameters::Cursor::SetSampler(TextureSamplerDescriptor const& sampler) const
    {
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
                        ValidateShaderBuffer(owner_, n, *b, &graph);
                    else if (auto image = std::get_if<ImageBinding>(&slot.value))
                        ValidateShaderImage(owner_, n, image->image, image->view, &graph);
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
    }
}
