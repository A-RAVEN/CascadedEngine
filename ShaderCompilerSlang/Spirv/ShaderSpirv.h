#pragma once
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

enum class ECompileShaderType : uint8_t;
namespace ShaderCompilerSlang::target_layout { struct Layout; }

// Compiler-owned SPIR-V transforms. Consumers validate the actual bytes they
// are about to publish, including programs from other compiler implementations.
namespace shader_spirv
{
    std::vector<uint8_t> Lower(std::span<const uint8_t> input);
    void Validate(std::span<const uint8_t> code);
    void ValidateProgram(std::span<const uint8_t> code, std::string_view entry, ECompileShaderType stage,
                         ShaderCompilerSlang::target_layout::Layout const& layout);
}
