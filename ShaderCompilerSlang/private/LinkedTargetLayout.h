#pragma once

#include <ShaderLayoutContract.h>
#include <slang.h>
#include <slang-com-ptr.h>
#include "ParameterLayout.h"

namespace ShaderCompilerSlang::target_layout
{
    namespace linked
    {
        namespace schema = parameter_layout::detail;
        using schema::Category;
        using schema::Fail;
        using schema::Kind;
        using schema::Scalar;
        using schema::Type;
        using schema::Variable;

        inline Number Known(Number value, std::string_view path)
        {
            if (value >= SLANG_UNKNOWN_SIZE) Fail(path, "unknown or unbounded target layout");
            return value;
        }

        inline SlangInt Checked(SlangInt value, std::string_view path)
        {
            if (value < 0) Fail(path, "invalid target range count or coordinate");
            return value;
        }

        inline std::string_view CategoryName(Category category, std::string_view path)
        {
            switch (category)
            {
            case Category::Uniform: return "byte";
            case Category::ShaderResource: return "t";
            case Category::SamplerState: return "s";
            case Category::ConstantBuffer: return "b";
            case Category::UnorderedAccess: return "u";
            case Category::DescriptorTableSlot: return "binding";
            case Category::RegisterSpace: return "space";
            case Category::SubElementRegisterSpace: return "subspace";
            default: return schema::CategoryName(category, path);
            }
        }

        // An element type can have a resource count and stride without a variable
        // offset. In particular, a Vulkan descriptor array has binding stride zero.
        inline void Offsets(std::vector<Offset>& into, std::string_view path, Variable* variable,
            Type* type = nullptr, bool array = false)
        {
            if (!type && variable) type = variable->getTypeLayout();
            if (!type) Fail(path, "missing offset layout");
            for (unsigned i = 0; i < type->getCategoryCount(); ++i)
            {
                const auto category = type->getCategoryByIndex(i);
                auto& offset = into.emplace_back();
                offset.category = CategoryName(category, path);
                offset.count = Known(type->getSize(category), path);
                if (variable)
                {
                    offset.index = Known(variable->getOffset(category), path);
                    if (schema::HasBindingSpace(category))
                        offset.space = Known(variable->getBindingSpace(category), path);
                }
                if (array)
                    offset.stride = Known(type->getElementStride(static_cast<SlangParameterCategory>(category)), path);
            }
        }

        inline void Ranges(Node& node, Type* type)
        {
            const auto& path = node.path;
            const auto sets = Checked(type->getDescriptorSetCount(), path);
            for (SlangInt set = 0; set < sets; ++set)
            {
                const auto count = Checked(type->getDescriptorSetDescriptorRangeCount(set), path);
                const auto space = Checked(type->getDescriptorSetSpaceOffset(set), path);
                for (SlangInt i = 0; i < count; ++i)
                {
                    auto& descriptor = node.descriptors.emplace_back();
                    descriptor.category = CategoryName(type->getDescriptorSetDescriptorRangeCategory(set, i), path);
                    descriptor.set = set;
                    descriptor.index = i;
                    descriptor.space = space;
                    descriptor.slot = Checked(type->getDescriptorSetDescriptorRangeIndexOffset(set, i), path);
                    descriptor.count = Checked(type->getDescriptorSetDescriptorRangeDescriptorCount(set, i), path);
                    descriptor.type = static_cast<Number>(type->getDescriptorSetDescriptorRangeType(set, i));
                }
            }

            const auto ranges = Checked(type->getBindingRangeCount(), path);
            for (SlangInt i = 0; i < ranges; ++i)
            {
                auto& range = node.ranges.emplace_back();
                range.type = static_cast<Number>(type->getBindingRangeType(i));
                range.count = Checked(type->getBindingRangeBindingCount(i), path);
                range.descriptors = Checked(type->getBindingRangeDescriptorRangeCount(i), path);
                // A parameter block can own a new space without using any local slots.
                if (!range.descriptors) continue;
                const auto set = Checked(type->getBindingRangeDescriptorSetIndex(i), path);
                if (set >= sets) Fail(path, "invalid descriptor set index");
                range.set = set;
                range.first = Checked(type->getBindingRangeFirstDescriptorRangeIndex(i), path);
                const Number count = Checked(type->getDescriptorSetDescriptorRangeCount(set), path);
                if (range.first > count || range.descriptors > count - range.first)
                    Fail(path, "binding range exceeds its descriptor set");
            }

            const auto children = Checked(type->getSubObjectRangeCount(), path);
            for (SlangInt i = 0; i < children; ++i)
            {
                auto& child = node.subobjects.emplace_back();
                child.range = Checked(type->getSubObjectRangeBindingRangeIndex(i), path);
                if (child.range >= node.ranges.size()) Fail(path, "invalid subobject range");
                child.space = Checked(type->getSubObjectRangeSpaceOffset(i), path);
                Offsets(child.offsets, path, type->getSubObjectRangeOffset(i));
            }
        }

        inline void Value(Node& node, Type* type)
        {
            node.scalar = schema::ScalarName(type->getScalarType(), node.path);
            node.rows = type->getRowCount();
            node.columns = type->getColumnCount();
            if (!node.rows || !node.columns) Fail(node.path, "missing value dimensions");
            if (type->getKind() != Kind::Matrix) return;
            const auto mode = type->getMatrixLayoutMode();
            if (mode != SLANG_MATRIX_LAYOUT_ROW_MAJOR && mode != SLANG_MATRIX_LAYOUT_COLUMN_MAJOR)
                Fail(node.path, "unknown matrix major order");
            const bool row = mode == SLANG_MATRIX_LAYOUT_ROW_MAJOR;
            node.major = row ? "row" : "column";
            node.matrixStride = MatrixPitch(node);
            if (!node.matrixStride) Fail(node.path, "matrix vector spacing disagrees with linked layout");
        }

        inline void Resource(Node& node, Type* type)
        {
            node.access = schema::AccessName(type->getResourceAccess(), node.path);
            node.shape = type->getResourceShape();
            switch (node.shape & SLANG_RESOURCE_BASE_SHAPE_MASK)
            {
            case SLANG_STRUCTURED_BUFFER: node.resource = "structuredBuffer"; return;
            case SLANG_BYTE_ADDRESS_BUFFER: node.resource = "byteAddressBuffer"; return;
            case SLANG_TEXTURE_BUFFER: node.resource = "typedBuffer"; break;
            case SLANG_TEXTURE_1D: case SLANG_TEXTURE_2D: case SLANG_TEXTURE_3D:
            case SLANG_TEXTURE_CUBE: case SLANG_TEXTURE_SUBPASS:
                node.resource = "texture";
                break;
            default: Fail(node.path, "unsupported resource shape " + std::to_string(node.shape));
            }
            auto* result = type->getResourceResultType();
            if (!result || (result->getKind() != Kind::Scalar && result->getKind() != Kind::Vector))
                Fail(node.path, "missing scalar or vector resource result");
            node.scalar = schema::ScalarName(result->getScalarType(), node.path);
            node.columns = result->getColumnCount();
            if (!node.columns) Fail(node.path, "unknown resource result width");
        }

        inline std::string TypeName(Type* type)
        {
            if (type->getKind() == Kind::Struct)
            {
                Slang::ComPtr<ISlangBlob> name;
                if (SLANG_SUCCEEDED(type->getType()->getFullName(name.writeRef())) && name && name->getBufferSize())
                {
                    const auto* data = static_cast<const char*>(name->getBufferPointer());
                    const auto size = name->getBufferSize();
                    if (data) return std::string(data, size - (data[size - 1] == '\0'));
                }
            }
            const auto* name = type->getName();
            return name ? name : "";
        }

        inline std::string Name(Variable* variable, std::string_view path)
        {
            const auto* name = variable ? variable->getName() : nullptr;
            if (!name || !*name) Fail(path, "missing variable name");
            return name;
        }

        inline void Visit(Layout& layout, std::string const& path, std::string const& name,
            Variable* variable, Type* type = nullptr, Number parent = missing,
            Number fieldRange = missing, unsigned depth = 0)
        {
            if (depth >= 64) Fail(path, "target layout nesting is too deep");
            if (!type && variable) type = variable->getTypeLayout();
            if (!type || !type->getType()) Fail(path, "missing linked type layout");
            const auto kind = type->getKind();
            // Recursive calls may reallocate nodes. Retain only the parent's
            // index and the caller-owned path across visits to children.
            const auto index = layout.nodes.size();
            auto& node = layout.nodes.emplace_back();
            node.parent = parent;
            node.fieldRange = fieldRange;
            node.path = path;
            node.name = name;
            node.kind = schema::KindName(kind, path);
            node.typeName = TypeName(type);
            node.size = Known(type->getSize(), path);
            node.stride = Known(type->getStride(), path);
            const auto alignment = type->getAlignment();
            if (alignment < 0 || (node.size && (!alignment || node.stride < node.size)))
                Fail(path, "invalid byte alignment or stride");
            node.alignment = alignment;
            Offsets(node.offsets, path, variable, type, kind == Kind::Array);
            Ranges(node, type);

            switch (kind)
            {
            case Kind::Scalar: case Kind::Vector: case Kind::Matrix:
                Value(node, type);
                break;
            case Kind::Struct:
                for (unsigned i = 0; i < type->getFieldCount(); ++i)
                {
                    auto* field = type->getFieldByIndex(i);
                    const auto fieldName = Name(field, path);
                    const auto offset = Checked(type->getFieldBindingRangeOffset(i), path);
                    Visit(layout, path + "." + fieldName, fieldName, field, nullptr, index, offset, depth + 1);
                }
                break;
            case Kind::Array:
                node.length = Known(type->getElementCount(), path);
                if (!node.length) Fail(path, "unknown fixed array length");
                for (auto const& offset : node.offsets)
                    if (offset.category == "byte") node.elementStride = offset.stride;
                Visit(layout, path + "[]", "", nullptr, type->getElementTypeLayout(), index, missing, depth + 1);
                break;
            case Kind::ConstantBuffer: case Kind::ParameterBlock:
                Offsets(node.container, path, type->getContainerVarLayout());
                Visit(layout, path + "->", "", type->getElementVarLayout(), nullptr, index, missing, depth + 1);
                break;
            case Kind::SamplerState:
                node.access = schema::AccessName(type->getResourceAccess(), path);
                break;
            case Kind::Resource:
                Resource(node, type);
                if (node.resource == "structuredBuffer")
                {
                    // Slang exposes the record sequence as a synthetic array.
                    // Retain its origin and pitch without inventing an array length.
                    auto* content = type->getContentVarLayout();
                    auto* sequence = content ? content->getTypeLayout() : nullptr;
                    if (!sequence) Fail(path, "missing structured-buffer content");
                    node.elementStride = Known(sequence->getElementStride(SLANG_PARAMETER_CATEGORY_UNIFORM), path);
                    if (!node.elementStride) Fail(path, "missing structured-buffer stride");
                    auto* record = sequence->getElementTypeLayout();
                    if (!record) Fail(path, "missing structured-buffer record");
                    Visit(layout, path + "[record]", "", content, record, index, missing, depth + 1);
                }
                break;
            default: break; // KindName rejects unsupported kinds.
            }
        }
    }

    inline Layout Build(slang::ProgramLayout* layout, std::string target)
    {
        if (!layout) linked::Fail("program", "missing linked target layout");
        Layout result;
        result.target = std::move(target);
        for (unsigned i = 0; i < layout->getParameterCount(); ++i)
        {
            auto* parameter = layout->getParameterByIndex(i);
            const auto name = linked::Name(parameter, "globals");
            linked::Visit(result, name, name, parameter);
        }
        for (SlangUInt i = 0; i < layout->getEntryPointCount(); ++i)
        {
            auto* entry = layout->getEntryPointByIndex(i);
            if (!entry || !entry->getName() || !*entry->getName()) linked::Fail("entries", "missing entry name");
            auto stage = linked::schema::StageName(entry->getStage(), entry->getName());
            result.entries.push_back(std::string(stage) + ":" + entry->getName());
            const auto prefix = "entries." + result.entries.back() + ".";
            for (unsigned p = 0; p < entry->getParameterCount(); ++p)
            {
                auto* parameter = entry->getParameterByIndex(p);
                const auto name = linked::Name(parameter, prefix);
                linked::Visit(result, prefix + name, name, parameter);
            }
            if (auto* output = entry->getResultVarLayout())
            {
                auto* type = output->getTypeLayout();
                if (!type || !type->getType()) linked::Fail(prefix + "$result", "missing output type");
                if (type->getKind() != linked::Kind::Scalar || type->getScalarType() != linked::Scalar::Void)
                    linked::Visit(result, prefix + "$result", "$result", output);
            }
        }
        Validate(result, result.target);
        return result;
    }
}
