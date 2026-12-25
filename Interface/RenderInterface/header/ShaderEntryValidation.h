#pragma once
#include <Compiler.h>
#include <ShaderBindings.h>

namespace graphics_backend
{
    // The hierarchy flattens container and array edges, but keeps every
    // named field. Retain the complete path, including same-named leaves.
    inline void VisitShaderEntryUsage(auto& info, auto visit)
    {
        using Type = ShaderCompilerSlang::EShaderResourceType;
        std::vector<std::string> paths;
        auto child = [](std::string const& parent, auto const& field) {
            auto name = field.c_str();
            if (!name || !*name) throw std::runtime_error("Unnamed shader binding");
            return parent.empty() ? std::string(name) : parent + "." + name;
        };
        for (auto& node : info.m_BindingDataHierarchies)
        {
            auto path = node.m_ParentID < 0 ? std::string{} : child(paths.at(node.m_ParentID), node.m_Name);
            paths.push_back(path);
            if (node.m_SelfUniformBufferID != -1)
                visit(path, ShaderBindingKind::Constant, node.m_SelfUniformUsage);
            for (auto& field : node.m_Bindings)
            {
                auto type = field.m_ResourceType;
                auto kind = type == Type::eSampler ? ShaderBindingKind::Sampler :
                    type == Type::eTexture || type == Type::eRWTexture ? ShaderBindingKind::Image : ShaderBindingKind::Buffer;
                visit(child(path, field.m_Name), kind, field.m_Usage);
            }
        }
    }

    inline void ValidateShaderEntries(ShaderCompilerSlang::ShaderBindingInfo const& info,
        size_t programs, size_t ranges)
    {
        using ShaderCompilerSlang::ShaderEntryUsage;
        using ShaderCompilerSlang::EntryUsageKind;
        auto check = [&](ShaderEntryUsage const& usage) {
            if (!usage.Valid(programs) || usage.kind == EntryUsageKind::Legacy)
                throw std::runtime_error("Invalid shader entry membership");
        };
        for (auto const& hierarchy : info.m_BindingDataHierarchies)
        {
            auto const& uniform = hierarchy.m_SelfUniformUsage;
            if (hierarchy.m_SelfUniformBufferID != -1) check(uniform);
            else if (uniform.kind != EntryUsageKind::Unbound || uniform.count || !uniform.words.empty())
                throw std::runtime_error("Unexpected uniform entry membership");
            for (auto const& binding : hierarchy.m_Bindings) check(binding.m_Usage);
        }
        if (info.m_NativeUsage.ranges.size() != ranges)
            throw std::runtime_error("Shader descriptor membership count mismatch");
        for (auto const& usage : info.m_NativeUsage.ranges) check(usage);
    }

    // The v3 prefix also stores a flattened copy per descriptor. Match those
    // copies to the reflection hierarchy in its breadth-first binding order.
    inline void ValidateShaderDescriptorCopies(ShaderCompilerSlang::ShaderBindingInfo const& info,
        auto const& uniforms, auto const& images, auto const& buffers, auto const& samplers)
    {
        size_t uniform = 0, buffer = 0, image = 0, sampler = 0;
        auto verify = [](auto const& descriptor, auto const& usage, uint32_t space, uint32_t slot) {
            auto const& copy = descriptor.usageMask;
            if (descriptor.spaceID != space || descriptor.bindingID != slot || copy.kind != usage.kind ||
                copy.count != usage.count || copy.words != usage.words)
                throw std::runtime_error("Inconsistent shader descriptor membership");
        };
        std::vector<int32_t> ids{info.m_RootHierarchyID};
        for (size_t i = 0; i < ids.size(); ++i)
        {
            auto const& node = info.m_BindingDataHierarchies.at(ids[i]);
            ids.insert(ids.end(), node.m_SubBindingHierarchies.begin(), node.m_SubBindingHierarchies.end());
            if (ids.size() > info.m_BindingDataHierarchies.size())
                throw std::runtime_error("Invalid shader descriptor hierarchy");
            if (node.m_SelfUniformBufferID != -1)
                verify(uniforms.at(uniform++), node.m_SelfUniformUsage,
                    node.m_SelfUniformSpaceID, node.m_SelfUniformBufferID);
            for (auto const& field : node.m_Bindings)
            {
                using Kind = ShaderCompilerSlang::EShaderResourceType;
                auto check = [&](auto const& entry) {
                    verify(entry, field.m_Usage, field.m_BindingSpace, field.m_BindingID);
                };
                switch (field.m_ResourceType)
                {
                case Kind::eTexture: case Kind::eRWTexture: check(images.at(image++)); break;
                case Kind::eStructuredBuffer: case Kind::eRWStructuredBuffer: check(buffers.at(buffer++)); break;
                case Kind::eSampler: check(samplers.at(sampler++)); break;
                default: throw std::runtime_error("Unsupported shader descriptor type");
                }
            }
        }
        if (uniform != uniforms.size() || image != images.size() ||
            buffer != buffers.size() || sampler != samplers.size())
            throw std::runtime_error("Unexpected shader descriptors");
    }
}
