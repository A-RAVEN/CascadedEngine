#pragma once
#include <sha256.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <memory>

namespace ShaderCompilerSlang
{
    // Keep the exact downstream compiler loaded while Slang uses it. Looking at PATH
    // alone can select a different compiler from one already loaded by the host.
    class Toolchain
    {
        struct Downstream
        {
            HMODULE compiler = LoadLibraryW(L"dxcompiler.dll");
            HMODULE validator = LoadLibraryW(L"dxil.dll");
            ~Downstream()
            {
                if (validator) FreeLibrary(validator);
                if (compiler) FreeLibrary(compiler);
            }
        };
        std::unique_ptr<Downstream> dxc;
        std::once_flag init;
        static inline char anchor;

    public:
        std::string Identity(EShaderTargetType target)
        {
            auto identify = [](HMODULE handle) -> std::string {
                wchar_t text[32768];
                if (!handle) return {};
                auto length = GetModuleFileNameW(handle, text, std::size(text));
                if (!length || length == std::size(text)) return {};
                std::filesystem::path path(text);
                std::ifstream stream(path, std::ios::binary);
                SHA256 hash;
                char data[65536];
                while (stream)
                {
                    stream.read(data, sizeof(data));
                    hash.add(data, static_cast<size_t>(stream.gcount()));
                }
                if (stream.bad() || !stream.eof()) return {};
                return path.generic_string() + "#" + hash.getHash();
            };
            HMODULE plugin = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&anchor), &plugin);
            const auto owner = identify(plugin); // Includes options, reflection, lowering and SPIR-V validation.
            const auto slang = identify(GetModuleHandleW(L"slang-compiler.dll"));
            if (owner.empty() || slang.empty()) return {};
            auto common = owner + "|" + spGetBuildTagString() + "|" + slang;
            if (target == EShaderTargetType::eSpirV) return common + "|glsl_450|direct-spirv";
            if (target != EShaderTargetType::eDXIL) return {};
            std::call_once(init, [&] { dxc = std::make_unique<Downstream>(); });
            auto compiler = identify(dxc->compiler);
            if (compiler.empty()) return {};
            return common + "|sm_6_3|" + compiler + "|" + identify(dxc->validator);
        }
    };
}
