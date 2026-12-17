#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ShaderCompilerSlang::parameter_layout
{
    namespace detail
    {
        using Kind = slang::TypeReflection::Kind;
        using Scalar = slang::TypeReflection::ScalarType;
        using Type = slang::TypeLayoutReflection;
        using Variable = slang::VariableLayoutReflection;
        using Category = slang::ParameterCategory;

        [[noreturn]] inline void Fail(std::string_view path, std::string_view why)
        {
            throw std::runtime_error(std::string(path) + ": " + std::string(why));
        }

        inline std::string_view ScalarName(Scalar scalar, std::string_view path)
        {
            switch (scalar)
            {
            case Scalar::Bool: return "bool";
            case Scalar::Int8: return "int8";
            case Scalar::UInt8: return "uint8";
            case Scalar::Int16: return "int16";
            case Scalar::UInt16: return "uint16";
            case Scalar::Int32: return "int32";
            case Scalar::UInt32: return "uint32";
            case Scalar::Int64: return "int64";
            case Scalar::UInt64: return "uint64";
            case Scalar::Float16: return "float16";
            case Scalar::Float32: return "float32";
            case Scalar::Float64: return "float64";
            default: Fail(path, "unsupported scalar type");
            }
        }

        inline std::string_view KindName(Kind kind, std::string_view path)
        {
            switch (kind)
            {
            case Kind::Scalar: return "scalar";
            case Kind::Vector: return "vector";
            case Kind::Matrix: return "matrix";
            case Kind::Struct: return "struct";
            case Kind::Array: return "array";
            case Kind::ConstantBuffer: return "constantBuffer";
            case Kind::ParameterBlock: return "parameterBlock";
            case Kind::Resource: return "resource";
            case Kind::SamplerState: return "sampler";
            default: Fail(path, "unsupported type kind " + std::to_string(static_cast<unsigned>(kind)));
            }
        }

        inline std::string_view StageName(SlangStage stage, std::string_view path)
        {
            switch (stage)
            {
            case SLANG_STAGE_VERTEX: return "vertex";
            case SLANG_STAGE_HULL: return "hull";
            case SLANG_STAGE_DOMAIN: return "domain";
            case SLANG_STAGE_GEOMETRY: return "geometry";
            case SLANG_STAGE_FRAGMENT: return "fragment";
            case SLANG_STAGE_COMPUTE: return "compute";
            case SLANG_STAGE_RAY_GENERATION: return "rayGeneration";
            case SLANG_STAGE_INTERSECTION: return "intersection";
            case SLANG_STAGE_ANY_HIT: return "anyHit";
            case SLANG_STAGE_CLOSEST_HIT: return "closestHit";
            case SLANG_STAGE_MISS: return "miss";
            case SLANG_STAGE_CALLABLE: return "callable";
            case SLANG_STAGE_MESH: return "mesh";
            case SLANG_STAGE_AMPLIFICATION: return "amplification";
            case SLANG_STAGE_DISPATCH: return "dispatch";
            default: Fail(path, "unsupported entry stage");
            }
        }

        inline std::string_view CategoryName(Category category, std::string_view path)
        {
            switch (category)
            {
            case Category::ConstantBuffer: return "constantBuffer";
            case Category::ShaderResource: return "shaderResource";
            case Category::UnorderedAccess: return "unorderedAccess";
            case Category::SamplerState: return "samplerState";
            case Category::DescriptorTableSlot: return "descriptorTableSlot";
            case Category::RegisterSpace: return "registerSpace";
            case Category::SubElementRegisterSpace: return "subElementRegisterSpace";
            case Category::VaryingInput: return "varyingInput";
            case Category::VaryingOutput: return "varyingOutput";
            case Category::SpecializationConstant: return "specializationConstant";
            case Category::PushConstantBuffer: return "pushConstantBuffer";
            case Category::RayPayload: return "rayPayload";
            case Category::HitAttributes: return "hitAttributes";
            case Category::CallablePayload: return "callablePayload";
            case Category::ShaderRecord: return "shaderRecord";
            case Category::InputAttachmentIndex: return "inputAttachmentIndex";
            default: Fail(path, "unsupported layout category " + std::to_string(static_cast<unsigned>(category)));
            }
        }

        inline bool HasBindingSpace(Category category)
        {
            return category == Category::ConstantBuffer || category == Category::ShaderResource ||
                category == Category::UnorderedAccess || category == Category::SamplerState ||
                category == Category::DescriptorTableSlot;
        }

        inline bool IsSpace(Category category)
        {
            return category == Category::RegisterSpace || category == Category::SubElementRegisterSpace;
        }

        inline std::string_view AccessName(SlangResourceAccess access, std::string_view path)
        {
            switch (access)
            {
            case SLANG_RESOURCE_ACCESS_NONE: return "none";
            case SLANG_RESOURCE_ACCESS_READ: return "read";
            case SLANG_RESOURCE_ACCESS_READ_WRITE: return "readWrite";
            case SLANG_RESOURCE_ACCESS_RASTER_ORDERED: return "rasterOrdered";
            case SLANG_RESOURCE_ACCESS_APPEND: return "append";
            case SLANG_RESOURCE_ACCESS_CONSUME: return "consume";
            case SLANG_RESOURCE_ACCESS_WRITE: return "write";
            default: Fail(path, "unsupported resource access");
            }
        }

        inline std::size_t Finite(std::size_t value, std::string_view path, std::string_view field)
        {
            if (value == SLANG_UNBOUNDED_SIZE)
                Fail(path, std::string(field) + " is unbounded or unknown");
            return value;
        }

        struct Range
        {
            Category category;
            std::size_t space, begin, end;
            std::string path;
        };

        class Writer
        {
        public:
            // Hash the same byte contract that we export. This is a compatibility
            // marker, independent of the SHA-256 integrity check on the whole library.
            static std::uint64_t LayoutKey(Type* element)
            {
                Writer contract;
                contract.logical = true;
                contract.output = "parameter-v1:";
                contract.WriteType(element, "parameter", 0);
                std::uint64_t key = 14695981039346656037ull;
                for (unsigned char byte : contract.output)
                    key = (key ^ byte) * 1099511628211ull;
                return key ? key : 1;
            }

            std::string Program(slang::ProgramLayout* layout)
            {
                if (!layout) Fail("program", "missing linked layout");
                output = "{\"entries\":[";
                std::set<std::pair<std::string, std::string>> entries;
                for (SlangUInt i = 0; i < layout->getEntryPointCount(); ++i)
                {
                    auto* entry = layout->getEntryPointByIndex(i);
                    if (!entry || !entry->getName() || !*entry->getName())
                        Fail("entries[" + std::to_string(i) + "]", "missing entry name");
                    const std::string path = std::string("entries.") + entry->getName();
                    const auto stage = StageName(entry->getStage(), path);
                    if (!entries.emplace(stage, entry->getName()).second) Fail(path, "duplicate entry");
                    if (i) output += ',';
                    output += "{\"name\":";
                    Quote(entry->getName());
                    Text("stage", stage);
                    output += ",\"parameters\":";
                    Variables(entry->getParameterCount(), [&](unsigned p) { return entry->getParameterByIndex(p); },
                        path, std::nullopt, 0);
                    output += ",\"result\":";
                    auto* result = entry->getResultVarLayout();
                    auto* resultType = result ? result->getTypeLayout() : nullptr;
                    if (result && !resultType) Fail(path + ".$result", "missing type layout");
                    if (!resultType || (resultType->getKind() == Kind::Scalar && resultType->getScalarType() == Scalar::Void))
                        output += "null";
                    else
                        WriteVariable(result, "$result", path + ".$result", 0);
                    output += '}';
                }
                output += "],\"parameters\":";
                Variables(layout->getParameterCount(), [&](unsigned i) { return layout->getParameterByIndex(i); },
                    "parameters", std::nullopt, 0);
                output += '}';
                return std::move(output);
            }

        private:
            std::string output;
            bool logical = false;

            void Quote(std::string_view text)
            {
                constexpr char hex[] = "0123456789abcdef";
                output += '"';
                for (unsigned char c : text)
                {
                    if (c == '\\' || c == '"') output += '\\';
                    if (c < 0x20)
                    {
                        output += "\\u00";
                        output += hex[c >> 4];
                        output += hex[c & 15];
                    }
                    else output += static_cast<char>(c);
                }
                output += '"';
            }

            void Key(std::string_view key)
            {
                output += ',';
                Quote(key);
                output += ':';
            }

            void Text(std::string_view key, std::string_view text)
            {
                Key(key);
                Quote(text);
            }

            void Number(std::string_view key, std::size_t number)
            {
                Key(key);
                output += std::to_string(number);
            }

            Type* Layout(Variable* variable, std::string_view path)
            {
                auto* type = variable ? variable->getTypeLayout() : nullptr;
                if (!type || !type->getType()) Fail(path, "missing type layout");
                return type;
            }

            static void CheckRanges(Variable* variable, Type* type, const std::string& path,
                std::optional<std::size_t> enclosingBytes, std::vector<Range>& ranges)
            {
                for (unsigned i = 0; i < type->getCategoryCount(); ++i)
                {
                    const auto category = type->getCategoryByIndex(i);
                    if (category != Category::Uniform && !HasBindingSpace(category) && !IsSpace(category))
                        continue;
                    const auto count = Finite(type->getSize(category), path, "layout size");
                    if (count == 0) continue;
                    const auto begin = Finite(variable->getOffset(category), path, "offset");
                    const auto space = HasBindingSpace(category)
                        ? Finite(variable->getBindingSpace(category), path, "binding space") : 0;
                    if (count > (std::numeric_limits<std::size_t>::max)() - begin)
                        Fail(path, "layout extent overflows");
                    const auto end = begin + count;
                    if (category == Category::Uniform && enclosingBytes && end > *enclosingBytes)
                        Fail(path, "field exceeds its enclosing struct");
                    for (const auto& other : ranges)
                    {
                        if (other.category == category && other.space == space && begin < other.end && other.begin < end)
                            Fail(path, "layout overlaps " + other.path);
                    }
                    ranges.push_back({category, space, begin, end, path});
                }
            }

            template<class Get>
            void Variables(unsigned count, Get get, std::string_view parent,
                std::optional<std::size_t> enclosingBytes, unsigned depth)
            {
                std::set<std::string> names;
                std::vector<Range> ranges;
                output += '[';
                for (unsigned i = 0; i < count; ++i)
                {
                    auto* variable = get(i);
                    const auto* name = variable && variable->getVariable() ? variable->getName() : nullptr;
                    if (!name || !*name) Fail(std::string(parent) + '[' + std::to_string(i) + ']', "missing variable name");
                    const std::string path = std::string(parent) + '.' + name;
                    if (!names.emplace(name).second) Fail(path, "duplicate field or parameter");
                    CheckRanges(variable, Layout(variable, path), path, enclosingBytes, ranges);
                    if (i) output += ',';
                    WriteVariable(variable, name, path, depth);
                }
                output += ']';
            }

            void Bindings(std::string_view key, Variable* value, std::string_view path)
            {
                if (logical || !value || !value->getTypeLayout()) return;
                auto* type = value->getTypeLayout();
                bool first = true;
                for (unsigned i = 0; i < type->getCategoryCount(); ++i)
                {
                    const auto category = type->getCategoryByIndex(i);
                    if (category == Category::None || category == Category::Uniform) continue;
                    if (first)
                    {
                        Key(key);
                        output += '[';
                    }
                    else output += ',';
                    first = false;
                    output += "{\"category\":";
                    Quote(CategoryName(category, path));
                    const auto offset = Finite(value->getOffset(category), path, "binding offset");
                    Number(IsSpace(category) ? "space" : "slot", offset);
                    if (HasBindingSpace(category))
                        Number("space", Finite(value->getBindingSpace(category), path, "binding space"));
                    Number("count", Finite(type->getSize(category), path, "binding count"));
                    output += '}';
                }
                if (!first) output += ']';
            }

            void WriteVariable(Variable* variable, std::string_view name, std::string_view path, unsigned depth)
            {
                auto* type = Layout(variable, path);
                output += "{\"name\":";
                Quote(name);
                if (type->getSize(Category::Uniform))
                    Number("offset", Finite(variable->getOffset(Category::Uniform), path, "byte offset"));
                Bindings("bindings", variable, path);
                if (const auto* semantic = variable->getSemanticName(); semantic && *semantic)
                {
                    Text("semantic", semantic);
                    Number("semanticIndex", Finite(variable->getSemanticIndex(), path, "semantic index"));
                }
                Key("type");
                WriteType(type, path, depth);
                output += '}';
            }

            void WriteType(Type* type, std::string_view path, unsigned depth)
            {
                if (!type || !type->getType()) Fail(path, "missing type layout");
                if (depth >= 64) Fail(path, "type layout nesting is too deep");
                const auto kind = type->getKind();
                output += "{\"kind\":";
                Quote(KindName(kind, path));
                if (const auto* name = type->getName(); name && *name && (!logical || depth != 0))
                    Text("name", name);
                const auto bytes = Finite(type->getSize(Category::Uniform), path, "byte size");
                if (bytes)
                {
                    const auto alignment = type->getAlignment(Category::Uniform);
                    const auto stride = Finite(type->getStride(Category::Uniform), path, "byte stride");
                    if (alignment <= 0 || stride < bytes) Fail(path, "invalid byte alignment or stride");
                    Number("size", bytes);
                    if (!logical) Number("alignment", alignment);
                    Number("stride", stride);
                }
                else
                {
                    for (unsigned i = 0; i < type->getCategoryCount(); ++i)
                        if (type->getCategoryByIndex(i) == Category::Uniform) Fail(path, "missing byte size");
                }
                switch (kind)
                {
                case Kind::Scalar:
                case Kind::Vector:
                case Kind::Matrix:
                    ValueType(type, path);
                    break;
                case Kind::Struct:
                    Key("fields");
                    Variables(type->getFieldCount(), [&](unsigned i) { return type->getFieldByIndex(i); },
                        path, bytes, depth + 1);
                    break;
                case Kind::Array:
                {
                    const auto length = Finite(type->getElementCount(), path, "array length");
                    if (!length) Fail(path, "unknown fixed array length");
                    Number("length", length);
                    if (bytes)
                    {
                        const auto stride = Finite(type->getElementStride(SLANG_PARAMETER_CATEGORY_UNIFORM), path, "array element stride");
                        if (!stride) Fail(path, "missing array element stride");
                        Number("elementStride", stride);
                    }
                    Key("element");
                    WriteType(type->getElementTypeLayout(), std::string(path) + "[]", depth + 1);
                    break;
                }
                case Kind::ConstantBuffer:
                case Kind::ParameterBlock:
                {
                    auto* element = type->getElementVarLayout();
                    auto* elementType = Layout(element, path);
                    if (!logical && kind == Kind::ParameterBlock)
                        Number("layoutKey", LayoutKey(elementType));
                    Bindings("containerBindings", type->getContainerVarLayout(), path);
                    Bindings("elementBindings", element, path);
                    if (elementType->getSize(Category::Uniform))
                        Number("elementOffset", Finite(element->getOffset(Category::Uniform), path, "element byte offset"));
                    Key("element");
                    WriteType(elementType, path, depth + 1);
                    break;
                }
                case Kind::Resource:
                    ResourceType(type, path, depth);
                    break;
                case Kind::SamplerState:
                    Text("access", AccessName(type->getResourceAccess(), path));
                    break;
                default: break; // KindName rejects kinds outside this schema.
                }
                output += '}';
            }

            void ValueType(Type* type, std::string_view path)
            {
                Text("scalar", ScalarName(type->getScalarType(), path));
                const auto rows = type->getRowCount();
                const auto columns = type->getColumnCount();
                if (!rows || !columns) Fail(path, "unknown value dimensions");
                Number("rows", rows);
                Number("columns", columns);
                if (type->getKind() != Kind::Matrix) return;
                switch (type->getMatrixLayoutMode())
                {
                case SLANG_MATRIX_LAYOUT_ROW_MAJOR: Text("major", "row"); break;
                case SLANG_MATRIX_LAYOUT_COLUMN_MAJOR: Text("major", "column"); break;
                default: Fail(path, "unknown matrix major order");
                }
            }

            void ResourceType(Type* type, std::string_view path, unsigned depth)
            {
                Text("access", AccessName(type->getResourceAccess(), path));
                const auto shape = type->getResourceShape();
                std::string_view dimension;
                switch (shape & SLANG_RESOURCE_BASE_SHAPE_MASK)
                {
                case SLANG_STRUCTURED_BUFFER:
                {
                    Text("resource", "structuredBuffer");
                    auto* element = type->getElementTypeLayout();
                    if (!element || !element->getSize(Category::Uniform)) Fail(path, "missing structured-buffer element bytes");
                    const auto stride = Finite(element->getStride(Category::Uniform), path, "structured-buffer element stride");
                    if (!stride) Fail(path, "missing structured-buffer element stride");
                    Number("elementStride", stride);
                    Key("element");
                    WriteType(element, std::string(path) + "[]", depth + 1);
                    return;
                }
                case SLANG_BYTE_ADDRESS_BUFFER:
                    Text("resource", "byteAddressBuffer");
                    return;
                case SLANG_TEXTURE_1D: dimension = "1d"; break;
                case SLANG_TEXTURE_2D: dimension = "2d"; break;
                case SLANG_TEXTURE_3D: dimension = "3d"; break;
                case SLANG_TEXTURE_CUBE: dimension = "cube"; break;
                default: Fail(path, "unsupported resource shape " + std::to_string(shape));
                }
                if (shape & SLANG_TEXTURE_FEEDBACK_FLAG) Fail(path, "unsupported feedback resource");
                Text("resource", "texture");
                Text("dimension", dimension);
                auto* result = type->getResourceResultType();
                if (!result || (result->getKind() != Kind::Scalar && result->getKind() != Kind::Vector))
                    Fail(path, "unsupported texture result type");
                auto const scalar = ScalarName(result->getScalarType(), path);
                auto const columns = result->getColumnCount();
                if (!columns) Fail(path, "unknown texture result width");
                // parameter-v1 originally encoded the engine's float4 textures
                // implicitly. Preserve that key, but never alias other texel types.
                if (!logical || scalar != "float32" || columns != 4)
                {
                    Text("resultScalar", scalar);
                    Number("resultColumns", columns);
                }
                if (shape & SLANG_TEXTURE_ARRAY_FLAG) output += ",\"arrayed\":true";
                if (shape & SLANG_TEXTURE_MULTISAMPLE_FLAG) output += ",\"multisampled\":true";
                if (shape & SLANG_TEXTURE_SHADOW_FLAG) output += ",\"shadow\":true";
            }
        };
    }

    inline std::string Reflect(slang::ProgramLayout* layout)
    {
        return detail::Writer{}.Program(layout);
    }

    inline std::uint64_t TryLayoutKey(slang::TypeLayoutReflection* element)
    {
        try { return detail::Writer::LayoutKey(element); }
        catch (const std::runtime_error&) { return 0; } // Generic shaders may use unsupported types.
    }
}
