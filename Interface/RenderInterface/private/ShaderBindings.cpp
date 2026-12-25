#include <ShaderBindings.h>
#include <ShaderLayoutContract.h>
#include <algorithm>
#include <limits>

namespace graphics_backend
{
    namespace tl = ShaderCompilerSlang::target_layout;

    void CheckShaderBindingCapacity(ShaderBindingRange const& r, uint64_t first, uint64_t capacity)
    {
        if (!r.count || first > capacity || r.count > capacity - first)
            throw std::invalid_argument(r.path + " descriptor range exceeds capacity");
    }

    void CopyShaderBytes(std::string const& path, std::span<unsigned char> dst, std::span<unsigned char const> src,
        uint64_t count, uint64_t stride, uint64_t size)
    {
        if (!count || !size) return;
        auto limit = (std::min)(dst.size(), src.size());
        if (size > limit || (count > 1 && (stride < size || count - 1 > (limit - size) / stride)))
            throw std::invalid_argument(path + " uniform range exceeds byte capacity");
        if (count == 1 || size == stride)
            std::memcpy(dst.data(), src.data(), count * size);
        else for (uint64_t i = 0; i < count; ++i)
            std::memcpy(dst.data() + i * stride, src.data() + i * stride, size);
    }

    namespace
    {
        bool IsRoot(tl::Node const& n)
        {
            return n.parent == tl::missing && !n.path.starts_with("entries.");
        }

        uint32_t Position(uint64_t value, std::string const& path)
        {
            if (value > UINT32_MAX) throw std::invalid_argument(path + " invalid binding position");
            return static_cast<uint32_t>(value);
        }

        // Register classes have independent origins. The next PB opens a
        // child space, while a CB inherits its parent's register offsets.
        struct Origin
        {
            uint32_t space = 0, childSpace = 0, binding = 0, b = 0, t = 0, u = 0, s = 0;
            Origin Add(tl::Node const& node, std::vector<tl::Offset> const& offsets) const
            {
                auto result = *this;
                for (auto const& off : offsets)
                {
                    if (off.index == tl::missing || off.category == "byte") continue;
                    auto add = [&](uint32_t& field) {
                        field = Position(uint64_t(field) + Position(off.index, node.path), node.path);
                    };
                    if (off.category == "subspace") add(result.childSpace);
                    if (off.category == "binding") add(result.binding);
                    if (off.category == "b") add(result.b);
                    if (off.category == "t") add(result.t);
                    if (off.category == "u") add(result.u);
                    if (off.category == "s") add(result.s);
                    if (off.category != "subspace" && off.space != tl::missing && off.space)
                        result.space = Position(uint64_t(space) + Position(off.space, node.path), node.path);
                }
                return result;
            }
        };
    }

    bool UsesShaderBindings(ShaderBindingLayout const& layout)
    {
        bool hasBlock = false;
        for (auto const& n : layout.nodes)
            if (IsRoot(n))
            {
                // Loose globals do not have a ShaderStruct in the binding dictionary.
                if (n.kind != "constantBuffer" && n.kind != "parameterBlock") return false;
                hasBlock = true;
            }
        return hasBlock;
    }

    class ShaderBindingPlanBuilder
    {
        using Lookup = std::function<ShaderParameters const*(std::string const&)>;
        using Cursors = std::vector<ShaderParameters::Cursor>;
        ShaderBindingLayout const& layout;
        bool vk;
        std::vector<std::vector<size_t>> fields;
        ShaderBindingPlan plan;
        std::string block;
        bool validateOnly = false;
        bool locationsOnly = false;
        uint32_t resourceOffset = 0, samplerOffset = 0;

        void Add(tl::Node const& n, ShaderBindingKind kind, Origin base, std::vector<uint32_t> const& dims,
            Cursors const& sources, uint32_t byteSize = 0)
        {
            if (validateOnly)
            {
                if (kind != ShaderBindingKind::Constant)
                    for (size_t i = 0; i < sources.size(); ++i)
                        if (!sources[i].Assigned())
                        {
                            auto path = n.path;
                            auto flat = i;
                            for (auto dim = dims.rbegin(); dim != dims.rend(); ++dim)
                            {
                                auto pos = path.rfind("[]");
                                if (pos == std::string::npos || !*dim) break;
                                path.replace(pos, 2, "[" + std::to_string(flat % *dim) + "]");
                                flat /= *dim;
                            }
                            throw std::invalid_argument(n.path + " missing descriptor element " + std::to_string(i) +
                                (path != n.path ? " at " + path : ""));
                        }
                return;
            }
            auto& r = plan.emplace_back();
            r.kind = kind;
            r.path = n.path;
            r.block = block;
            r.writable = n.access == "readWrite" || n.access == "write";
            r.space = base.space;
            r.slot = vk ? base.binding : kind == ShaderBindingKind::Constant ? base.b :
                kind == ShaderBindingKind::Sampler ? base.s : r.writable ? base.u : base.t;
            r.byteSize = byteSize;
            r.dimensions = dims;
            r.count = 1;
            for (auto d : dims) r.count = Position(uint64_t(r.count) * d, n.path);
            if (!r.count || (!vk && r.count - 1 > UINT32_MAX - r.slot))
                throw std::invalid_argument(n.path + " invalid descriptor extent");
            if (!vk)
            {
                auto& first = kind == ShaderBindingKind::Sampler ? samplerOffset : resourceOffset;
                CheckShaderBindingCapacity(r, first, UINT32_MAX);
                r.tableOffset = first;
                first += r.count;
            }
            if (sources.empty()) return;
            if (sources.size() != r.count) throw std::invalid_argument(n.path + " invalid descriptor count");
            r.elements.reserve(r.count);
            for (auto const& c : sources)
            {
                auto& e = r.elements.emplace_back();
                if (kind == ShaderBindingKind::Constant)
                {
                    e.bytes.resize(byteSize);
                    CopyShaderBytes(n.path, e.bytes, c.Bytes(), 1, byteSize, byteSize);
                }
                else
                {
                    if (!c.Assigned()) throw std::invalid_argument(n.path + " missing descriptor element " +
                        std::to_string(r.elements.size() - 1));
                    if (kind == ShaderBindingKind::Image) { e.image = c.Image(); e.view = c.View(); }
                    else if (kind == ShaderBindingKind::Buffer) e.buffer = c.Buffer();
                    else e.sampler = c.Sampler();
                }
                e.assigned = true;
            }
        }

        void Visit(size_t id, Origin parent, std::vector<uint32_t> const& dims, Cursors const& sources)
        {
            auto const& n = layout.nodes.at(id);
            auto const& children = fields[id];
            auto base = parent.Add(n, n.offsets);
            if (n.kind == "parameterBlock" || n.kind == "constantBuffer")
            {
                if (n.kind == "parameterBlock") base = {base.childSpace, base.childSpace};
                auto child = children.at(0);
                auto size = Position(layout.nodes[child].size, n.path);
                if (size) Add(n, ShaderBindingKind::Constant, base.Add(n, n.container), dims, sources, size);
                Visit(child, base, dims, sources);
            }
            else if (n.kind == "struct")
            {
                for (size_t i = 0; i < children.size(); ++i)
                {
                    auto child = children[i];
                    if (layout.nodes[child].ranges.empty()) continue;
                    Cursors selected;
                    selected.reserve(sources.size());
                    for (auto const& c : sources) selected.push_back(c.FieldAt(i));
                    Visit(child, base, dims, selected);
                }
            }
            else if (n.kind == "array")
            {
                auto shape = dims;
                auto width = Position(n.length, n.path);
                shape.push_back(width);
                Cursors selected;
                selected.reserve(Position(sources.size() * uint64_t(width), n.path));
                for (auto const& c : sources)
                    for (uint32_t i = 0; i < width; ++i) selected.push_back(c.Element(i));
                Visit(children.at(0), base, shape, selected);
            }
            else if (n.kind == "sampler") Add(n, ShaderBindingKind::Sampler, base, dims, sources);
            else if (n.kind == "resource")
            {
                if (n.resource == "texture") Add(n, ShaderBindingKind::Image, base, dims, sources);
                else if (n.resource == "structuredBuffer" ||
                    (locationsOnly && (n.resource == "byteAddressBuffer" || n.resource == "typedBuffer")))
                    Add(n, ShaderBindingKind::Buffer, base, dims, sources);
                else throw std::invalid_argument(n.path + " unsupported resource " + n.resource);
            }
        }
    public:
        explicit ShaderBindingPlanBuilder(ShaderBindingLayout const& input)
            : layout(input), vk(input.target == "spirv"), fields(input.nodes.size())
        {
            for (size_t i = 0; i < input.nodes.size(); ++i)
                if (input.nodes[i].parent != tl::missing) fields.at(input.nodes[i].parent).push_back(i);
        }

        void Validate(ShaderParameters const& parameters)
        {
            validateOnly = true;
            Visit(parameters.Layout().node, {}, {}, {const_cast<ShaderParameters&>(parameters).Root()});
        }

        ShaderBindingPlan Locations()
        {
            locationsOnly = true;
            return Build({});
        }

        ShaderBindingPlan Build(Lookup const& find)
        {
            for (size_t id = 0; id < layout.nodes.size(); ++id)
            {
                auto const& n = layout.nodes[id];
                if (!IsRoot(n)) continue;
                block = n.name;
                Cursors roots;
                if (find)
                {
                    auto p = find(block);
                    if (!p) throw std::invalid_argument(n.path + " missing shader parameters");
                    auto const& ref = p->Layout();
                    auto index = fields.at(id).at(0);
                    if (ref.layout.get() != &layout || ref.node != index)
                    {
                        auto a = tl::Describe(*ref.layout, ref.node);
                        auto b = tl::Describe(layout, index);
                        if (a.physical != b.physical || a.logical != b.logical)
                            throw std::invalid_argument(n.path + " incompatible parameter layout");
                    }
                    // Traversal only populates lazy container storage and the
                    // ordinary-byte cache of linked children. Never write a field.
                    roots.push_back(const_cast<ShaderParameters*>(p)->Root());
                }
                Visit(id, {}, {}, roots);
            }
            return std::move(plan);
        }
    };

    void ValidateShaderBindingElements(ShaderParameters const& parameters)
    {
        ShaderBindingPlanBuilder(*parameters.Layout().layout).Validate(parameters);
    }

    ShaderBindingPlan DescribeShaderEntryLocations(ShaderBindingLayout const& layout)
    {
        return ShaderBindingPlanBuilder(layout).Locations();
    }

    ShaderBindingPlan DescribeShaderBindings(ShaderBindingLayout const& layout)
    {
        return ShaderBindingPlanBuilder(layout).Build({});
    }

    ShaderBindingPlan ResolveShaderBindings(ShaderBindingLayout const& layout,
        std::function<ShaderParameters const*(std::string const&)> const& find)
    {
        if (!find) throw std::invalid_argument("Missing parameter lookup");
        return ShaderBindingPlanBuilder(layout).Build(find);
    }
}
