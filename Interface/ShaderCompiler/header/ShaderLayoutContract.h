#pragma once
#include "ShaderTargetLayoutCodec.h"
#include <algorithm>
#include <set>
#include <string_view>
#include <tuple>

namespace ShaderCompilerSlang::target_layout
{
    // An identity is the canonical field stream, not a hash. Ignore binding
    // locations when comparing CPU data and ignore target padding for logical types.
    struct Contract
    {
        wire::Bytes logical, physical, resources;
    };

    inline Contract Describe(Layout const& layout, Number root)
    {
        Contract result;
        wire::Encoder logical{result.logical}, physical{result.physical}, bindings{result.resources};
        if (root >= layout.nodes.size()) throw std::out_of_range("Invalid layout root");
        for (Number i = root; i < layout.nodes.size(); ++i)
        {
            auto const& n = layout.nodes[i];
            if (i != root && n.parent < root) break;
            if (i != root && n.parent == missing) break;
            logical.Write(i == root ? missing : n.parent - root);
            logical.Write(i == root ? std::string{} : n.name);
            logical.Write(n.kind);
            logical.Write(n.scalar);
            logical.Write(n.resource);
            logical.Write(n.access);
            logical.Write(n.shape);
            logical.Write(n.rows);
            logical.Write(n.columns);
            logical.Write(n.length);
            physical.Write(n.size);
            physical.Write(n.alignment);
            physical.Write(n.stride);
            physical.Write(n.elementStride);
            physical.Write(n.matrixStride);
            physical.Write(n.major);
            bindings.Write(n.fieldRange);
            bindings.Write(n.container);
            bindings.Write(n.ranges);
            bindings.Write(n.descriptors);
            bindings.Write(n.subobjects);
            const auto bytes = std::count_if(n.offsets.begin(), n.offsets.end(),
                [](Offset const& o) { return o.category == "byte"; });
            bindings.Write(Number(n.offsets.size() - bytes));
            physical.Write(Number(i == root ? 0 : bytes));
            for (auto const& o : n.offsets)
            {
                if (o.category != "byte") bindings.Write(o);
                else if (i != root) physical.Write(o);
            }
        }
        return result;
    }

    inline Number MatrixPitch(Node const& n)
    {
        if (!n.size) return missing; // No uniform storage for stage varyings.
        const auto scalar = std::string_view(n.scalar);
        const Number bytes = scalar == "int8" || scalar == "uint8" ? 1 :
            scalar == "float16" || scalar == "int16" || scalar == "uint16" ? 2 :
            scalar == "float32" || scalar == "int32" || scalar == "uint32" || scalar == "bool" ? 4 :
            scalar == "float64" || scalar == "int64" || scalar == "uint64" ? 8 : 0;
        const auto vectors = n.major == "row" ? n.rows : n.columns;
        const auto components = n.major == "row" ? n.columns : n.rows;
        if (!bytes || !vectors || !components || !n.alignment || components > (missing - n.alignment) / bytes)
            return 0;
        // Target-specific major-vector alignment. A last vector may omit tail padding.
        const auto width = components * bytes;
        const auto step = (width + n.alignment - 1) / n.alignment * n.alignment;
        if (vectors > missing / step || n.stride != vectors * step ||
            (n.size != n.stride && n.size != (vectors - 1) * step + width)) return 0;
        return step;
    }

    // A struct field's ranges are repeated in its parent with the field origin added.
    // Cross-check that projection before either representation is used for binding.
    inline void CheckFieldRanges(Node const& parent, Node const& field, std::string const& module)
    {
        auto fail = [&]() { throw std::runtime_error(module + ": " + field.path + ": inconsistent field mapping"); };
        auto descriptor = [&](Node const& n, Range const& r, Number j) -> Descriptor const& {
            auto it = std::find_if(n.descriptors.begin(), n.descriptors.end(),
                [&](auto const& d) { return d.set == r.set && d.index == r.first + j; });
            if (it == n.descriptors.end()) fail();
            return *it;
        };
        for (auto const& sub : field.subobjects)
        {
            auto it = std::find_if(parent.subobjects.begin(), parent.subobjects.end(),
                [&](auto const& b) { return b.range == field.fieldRange + sub.range; });
            if (it == parent.subobjects.end()) fail();
            for (auto const& local : sub.offsets)
            {
                auto same = [&](Offset const& x) { return x.category == local.category; };
                auto origin = std::find_if(field.offsets.begin(), field.offsets.end(), same);
                auto outer = std::find_if(it->offsets.begin(), it->offsets.end(), same);
                if (origin == field.offsets.end() || outer == it->offsets.end() ||
                    outer->index < local.index || outer->index - local.index != origin->index) fail();
            }
        }
        for (size_t i = 0; i < field.ranges.size(); ++i)
        {
            auto const& local = field.ranges[i];
            auto const& outer = parent.ranges[field.fieldRange + i];
            if (local.type != outer.type || local.count != outer.count || local.descriptors != outer.descriptors)
                fail();
            for (Number j = 0; j < outer.descriptors; ++j)
            {
                auto const& a = descriptor(field, local, j);
                auto const& b = descriptor(parent, outer, j);
                auto origin = std::find_if(field.offsets.begin(), field.offsets.end(),
                    [&](auto const& o) { return o.category == a.category; });
                if (origin == field.offsets.end() || a.category != b.category || a.type != b.type ||
                    a.count != b.count || b.space < a.space || b.space - a.space != origin->space ||
                    b.slot < a.slot || b.slot - a.slot != origin->index) fail();
            }
        }
    }

    inline void Validate(Layout const& layout, std::string const& module)
    {
        if (layout.version != 1 || (layout.target != "spirv" && layout.target != "dxil") ||
            layout.entries.empty())
            throw std::runtime_error(module + ": invalid shader layout header");
        std::set<std::string> paths, entries;
        for (auto const& name : layout.entries)
            if (name.empty() || !entries.emplace(name).second)
                throw std::runtime_error(module + ": missing or duplicate entry " + name);

        std::vector<Number> parents;
        std::vector<Number> ends(layout.nodes.size()), rangeEnds(layout.nodes.size());
        std::vector<size_t> children(layout.nodes.size());
        for (size_t i = 0; i < layout.nodes.size(); ++i)
        {
            auto const& n = layout.nodes[i];
            auto check = [&](bool ok, char const* why) {
                if (!ok) throw std::runtime_error(module + ": " + n.path + ": " + why);
            };
            check(!n.path.empty() && paths.emplace(n.path).second, "duplicate or missing layout path");
            constexpr std::string_view kinds[] = {"scalar", "vector", "matrix", "struct", "array",
                "resource", "constantBuffer", "parameterBlock", "sampler"};
            check(std::find(std::begin(kinds), std::end(kinds), n.kind) != std::end(kinds), "unknown layout kind");
            check(n.size != missing && n.alignment != missing && n.stride != missing, "missing storage layout");
            if (n.kind == "scalar" || n.kind == "vector" || n.kind == "matrix")
                check(!n.scalar.empty() && n.rows && n.columns && n.rows != missing && n.columns != missing,
                    "missing value type or dimensions");
            if (n.kind == "resource")
                check(!n.resource.empty() && !n.access.empty() && n.shape != missing &&
                    (n.resource != "structuredBuffer" || (n.elementStride && n.elementStride != missing)),
                    "missing resource layout");
            if (n.parent == missing)
                check(!n.name.empty() && (n.path == n.name ||
                    std::any_of(entries.begin(), entries.end(), [&](auto const& entry) {
                        return n.path == "entries." + entry + "." + n.name;
                    })), "invalid root path");
            while (!parents.empty() && parents.back() != n.parent) parents.pop_back();
            check(n.parent == missing || !parents.empty(), "invalid layout parent");
            check(parents.size() < 64, "layout nesting limit");
            parents.push_back(i);
            if (n.size)
                check(n.stride >= n.size && n.alignment,
                    "invalid size, alignment or stride");
            if (n.kind == "array")
                check(n.length && n.length != missing, "invalid array length");
            if (n.kind == "matrix")
                check((n.major == "row" || n.major == "column") &&
                    n.matrixStride && n.matrixStride == MatrixPitch(n), "invalid matrix vector spacing");
            auto validateOffsets = [&](auto const& offsets) {
                std::set<std::string_view> categories;
                for (auto const& o : offsets)
                    check(!o.category.empty() && o.count != missing && categories.emplace(o.category).second,
                        "invalid or duplicate offset category");
            };
            validateOffsets(n.offsets);
            validateOffsets(n.container);
            for (auto const& sub : n.subobjects) validateOffsets(sub.offsets);
            if (n.kind == "array" && n.size)
                check(std::any_of(n.offsets.begin(), n.offsets.end(), [&](Offset const& o) {
                    return o.category == "byte" && o.stride == n.elementStride;
                }), "inconsistent array element stride");
            if (n.parent != missing)
            {
                auto const& p = layout.nodes[n.parent];
                ++children[n.parent];
                if (p.kind == "struct")
                {
                    check(n.path == p.path + "." + n.name, "invalid field location");
                    check(n.fieldRange <= p.ranges.size() &&
                        n.ranges.size() <= p.ranges.size() - n.fieldRange, "field range outside parent");
                    if (!n.ranges.empty())
                    {
                        check(n.fieldRange >= rangeEnds[n.parent], "overlapping field ranges");
                        rangeEnds[n.parent] = n.fieldRange + n.ranges.size();
                    }
                    if (n.size)
                    {
                        auto o = std::find_if(n.offsets.begin(), n.offsets.end(),
                            [](Offset const& x){ return x.category == "byte"; });
                        check(o != n.offsets.end() && o->index != missing && o->index >= ends[n.parent] &&
                            o->index <= p.size && n.size <= p.size - o->index, "overlap or invalid byte offset");
                        ends[n.parent] = o->index + n.size;
                    }
                }
                else
                {
                    std::string_view suffix;
                    if (p.kind == "array") suffix = "[]";
                    else if (p.kind == "constantBuffer" || p.kind == "parameterBlock") suffix = "->";
                    else if (p.resource == "structuredBuffer") suffix = "[record]";
                    check(!suffix.empty() && n.name.empty() && n.path == p.path + std::string(suffix), "invalid element path");
                }
                if (p.resource == "structuredBuffer")
                    check(p.elementStride >= n.size, "structured buffer stride shorter than record");
                if (p.kind == "array" && n.size)
                    check(p.elementStride != missing && p.elementStride >= n.size && n.size <= p.size &&
                        p.length - 1 <= (p.size - n.size) / p.elementStride, "array exceeds storage");
            }
            std::set<std::pair<Number, Number>> referenced;
            for (auto const& r : n.ranges)
            {
                check(r.count != missing && r.type != missing && r.descriptors <= n.descriptors.size(),
                    "invalid binding range");
                if (!r.descriptors) continue;
                check(r.set != missing && r.first <= n.descriptors.size() - r.descriptors,
                    "descriptor range outside set");
                for (Number j = 0; j < r.descriptors; ++j)
                    check(referenced.emplace(r.set, r.first + j).second, "duplicate descriptor mapping");
            }
            std::set<std::pair<Number, Number>> ids;
            using Slot = std::tuple<Number, Number, std::string_view, Number>;
            std::map<Slot, Number> slots;
            for (auto const& d : n.descriptors)
            {
                check(!d.category.empty() && d.type != missing && d.space != missing && d.index != missing &&
                    d.set != missing && d.slot != missing && d.count != missing &&
                    ids.emplace(d.set, d.index).second, "invalid descriptor");
                // A Vulkan descriptor array occupies a single binding. A DXIL array consumes registers.
                const auto span = layout.target == "dxil" ? d.count : 1;
                check(span && span <= missing - d.slot &&
                    slots.emplace(Slot{d.set, d.space, d.category, d.slot}, d.slot + span).second,
                    "overlapping or invalid descriptor slots");
            }
            check(referenced == ids, "missing or orphaned descriptor mapping");
            if (n.parent != missing && layout.nodes[n.parent].kind == "struct")
                CheckFieldRanges(layout.nodes[n.parent], n, module);
            for (auto current = slots.begin(); current != slots.end(); ++current)
            {
                auto next = std::next(current);
                if (next == slots.end()) break;
                auto [set, space, category, slot] = current->first;
                check(next->first >= Slot{set, space, category, current->second}, "overlapping descriptor slots");
            }
            std::set<Number> subRanges;
            for (auto const& sub : n.subobjects)
                check(sub.range < n.ranges.size() && subRanges.insert(sub.range).second, "invalid subobject range");
        }
        for (size_t i = 0; i < layout.nodes.size(); ++i)
        {
            auto const& n = layout.nodes[i];
            if ((n.kind == "array" || n.kind == "constantBuffer" || n.kind == "parameterBlock" ||
                n.resource == "structuredBuffer") && children[i] != 1)
                throw std::runtime_error(module + ": " + n.path + ": missing or duplicate element");
        }
    }
}
