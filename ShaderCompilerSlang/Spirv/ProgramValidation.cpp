#include "ShaderSpirv.h"
#include <ShaderBindings.h>
#include <spirv/unified1/spirv.hpp>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace shader_spirv
{
    namespace
    {
        ECompileShaderType Stage(uint32_t model)
        {
            using enum ECompileShaderType;
            switch (model)
            {
            case spv::ExecutionModelVertex: return eVert;
            case spv::ExecutionModelTessellationControl: return eTessCtr;
            case spv::ExecutionModelTessellationEvaluation: return eTessEvl;
            case spv::ExecutionModelGeometry: return eGeom;
            case spv::ExecutionModelFragment: return eFrag;
            case spv::ExecutionModelGLCompute: return eComp;
            case spv::ExecutionModelTaskNV: case spv::ExecutionModelTaskEXT: return eAmplification;
            case spv::ExecutionModelMeshNV: case spv::ExecutionModelMeshEXT: return eMesh;
            case spv::ExecutionModelRayGenerationKHR: return eRaygen;
            case spv::ExecutionModelAnyHitKHR: return eAnyhit;
            case spv::ExecutionModelClosestHitKHR: return eClosehit;
            case spv::ExecutionModelMissKHR: return eMiss;
            case spv::ExecutionModelIntersectionKHR: return eIntersect;
            case spv::ExecutionModelCallableKHR: return eCallable;
            default: throw std::runtime_error("Unsupported SPIR-V execution model");
            }
        }

        struct Descriptor
        {
            uint32_t space = UINT32_MAX, binding = UINT32_MAX;
        };
    }

    void ValidateProgram(std::span<const uint8_t> code, std::string_view entry, ECompileShaderType stage,
                         ShaderCompilerSlang::target_layout::Layout const& layout)
    {
        using namespace graphics_backend;
        Validate(code);
        // Only inspect validated instructions. The runtime derives its table
        // from the same layout, which can include fields unused by this entry.
        bool typed = UsesShaderBindings(layout);
        auto plan = typed ? DescribeShaderBindings(layout) : ShaderBindingPlan{};
        std::vector<uint32_t> words(code.size()/4);
        std::memcpy(words.data(), code.data(), code.size());
        using Op = std::span<const uint32_t>;
        std::unordered_map<uint32_t, Descriptor> descriptors;
        std::unordered_map<uint32_t, Op> types;
        std::unordered_set<uint32_t> buffers;
        unsigned entries = 0;
        for (size_t i = 5; i < words.size();)
        {
            Op op(words.data() + i, words[i] >> 16);
            i += op.size();
            switch (op[0] & 0xffffu)
            {
            case spv::OpEntryPoint:
                if (++entries != 1 || entry != reinterpret_cast<char const*>(&op[3]) || Stage(op[1]) != stage)
                    throw std::runtime_error("SPIR-V entry name or stage mismatch");
                break;
            case spv::OpDecorate:
                if (op[2] == spv::DecorationBinding) descriptors[op[1]].binding = op[3];
                if (op[2] == spv::DecorationDescriptorSet) descriptors[op[1]].space = op[3];
                if (op[2] == spv::DecorationBufferBlock) buffers.emplace(op[1]);
                break;
            case spv::OpTypePointer: case spv::OpTypeArray: case spv::OpTypeImage:
            case spv::OpTypeStruct: case spv::OpTypeSampler:
                types.emplace(op[1], op);
                break;
            case spv::OpConstant:
                types.emplace(op[2], op);
                break;
            case spv::OpVariable:
            {
                if (!typed || (op[3] != spv::StorageClassUniformConstant && op[3] != spv::StorageClassUniform &&
                    op[3] != spv::StorageClassStorageBuffer)) break;
                auto position = descriptors[op[2]];
                auto matches = [&](ShaderBindingRange const& r) {
                    return r.space == position.space && r.slot == position.binding;
                };
                auto slot = std::find_if(plan.begin(), plan.end(), matches);
                auto id = types.at(op[1])[3];
                uint32_t count = 1;
                while ((types.at(id)[0] & 0xffffu) == spv::OpTypeArray)
                {
                    auto type = types.at(id);
                    auto constant = types.at(type[3]);
                    if (constant.size() != 4 || !constant[3] || count > UINT32_MAX / constant[3])
                        throw std::runtime_error("Invalid SPIR-V descriptor count");
                    count *= constant[3];
                    id = type[2];
                }
                auto element = types.at(id);
                ShaderBindingKind kind;
                switch (element[0] & 0xffffu)
                {
                case spv::OpTypeImage: kind = ShaderBindingKind::Image; break;
                case spv::OpTypeSampler: kind = ShaderBindingKind::Sampler; break;
                case spv::OpTypeStruct:
                    kind = op[3] == spv::StorageClassStorageBuffer || buffers.contains(id)
                        ? ShaderBindingKind::Buffer : ShaderBindingKind::Constant;
                    break;
                default: throw std::runtime_error("Unsupported SPIR-V descriptor type");
                }
                if (slot == plan.end() || slot->count != count || slot->kind != kind ||
                    (kind == ShaderBindingKind::Image && slot->writable != (element[7] == 2)))
                    throw std::runtime_error("SPIR-V descriptor mismatch at set " + std::to_string(position.space) +
                        " binding " + std::to_string(position.binding));
                break;
            }
            }
        }
        if (!entries) throw std::runtime_error("Missing SPIR-V entry");
    }
}
