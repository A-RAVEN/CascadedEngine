#pragma once
#include <ShaderParameters.h>
#include <functional>

namespace graphics_backend
{
    enum class ShaderBindingKind { Constant, Image, Buffer, Sampler };

    struct ShaderBindingValue
    {
        ImageHandle image;
        GPUTextureView view{};
        BufferHandle buffer;
        TextureSamplerDescriptor sampler{};
        std::vector<unsigned char> bytes;
        bool assigned = false;
    };

    // Positions are absolute in the target's own register namespace. Arrays
    // use a single binding on SPIR-V and consecutive registers on DXIL.
    struct ShaderBindingRange
    {
        ShaderBindingKind kind{};
        std::string block, path;
        uint32_t space = 0, slot = 0, count = 0, byteSize = 0;
        uint32_t tableOffset = 0; // DXIL heap offset, or zero for each independent Vulkan binding.
        bool writable = false;
        std::vector<uint32_t> dimensions;
        std::vector<ShaderBindingValue> elements;
    };

    using ShaderBindingPlan = std::vector<ShaderBindingRange>;
    using ShaderBindingLayout = ShaderCompilerSlang::target_layout::Layout;
    bool UsesShaderBindings(ShaderBindingLayout const& layout);
    // Metadata queries also cover mixed roots and buffers without a native parameter binder.
    ShaderBindingPlan DescribeShaderEntryLocations(ShaderBindingLayout const& layout);
    ShaderBindingPlan DescribeShaderBindings(ShaderBindingLayout const& layout);
    ShaderBindingPlan ResolveShaderBindings(ShaderBindingLayout const& layout,
        std::function<ShaderParameters const*(std::string const&)> const& find);
    void ValidateShaderBindingElements(ShaderParameters const& parameters);
    void CheckShaderBindingCapacity(ShaderBindingRange const& range, uint64_t first, uint64_t capacity);
    void CopyShaderBytes(std::string const& path, std::span<unsigned char> destination,
        std::span<unsigned char const> source, uint64_t count, uint64_t stride, uint64_t size);
}
