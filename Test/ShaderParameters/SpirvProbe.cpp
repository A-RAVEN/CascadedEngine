// Offline host. Proxy the public compiler contract to capture the exact entry
// programs seen by the real importer, or replace one after normal lowering.
#include <CACore/CAModuleManager.h>
#include <Compiler.h>
#include <ShaderSpirv.h>
#include <Windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    namespace fs = std::filesystem;
    using namespace ShaderCompilerSlang;

    std::vector<uint8_t> Read(fs::path const& file)
    {
        std::ifstream input(file, std::ios::binary);
        input.exceptions(std::ios::badbit | std::ios::failbit);
        std::vector<uint8_t> bytes(fs::file_size(file));
        input.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
        return bytes;
    }

    void Save(fs::path const& file, std::span<const uint8_t> bytes)
    {
        std::ofstream output(file, std::ios::binary);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.write(reinterpret_cast<char const*>(bytes.data()), bytes.size());
        output.close();
    }

    struct Capture final : IShaderCompiler
    {
        castl::shared_ptr<IShaderCompiler> compiler;
        fs::path directory, replacement;

        void AddInlcudePath(char const* path) override { compiler->AddInlcudePath(path); }
        void SetTarget(EShaderTargetType t) override { compiler->SetTarget(t); }
        void SetMacro(char const* name, char const* value) override { compiler->SetMacro(name, value); }
        void BeginCompileTask() override { compiler->BeginCompileTask(); }
        void EndCompileTask() override { compiler->EndCompileTask(); }
        void AddSourceFile(char const* path) override { compiler->AddSourceFile(path); }
        int AddEntryPoint(char const* name, ECompileShaderType type) override { return compiler->AddEntryPoint(name, type); }
        void EnableDebugInfo() override { compiler->EnableDebugInfo(); }
        void Compile() override { compiler->Compile(); }
        bool HasError() const override { return compiler->HasError(); }
        castl::string GetDiagnostics() const override { return compiler->GetDiagnostics(); }
        void const* GetOutputData(int i, uint64_t& len) const override { return compiler->GetOutputData(i, len); }
        target_layout::Layout const& GetTargetLayout(EShaderTargetType t) const override { return compiler->GetTargetLayout(t); }
        std::string CompileLayout() override { return compiler->CompileLayout(); }

        std::vector<ShaderCompileArtifact> CompileArtifacts(ShaderCompileMode mode) override
        {
            auto items = compiler->CompileArtifacts(mode);
            for (auto& item : items) CapturePrograms(item.result);
            return items;
        }
        ShaderCompileTrace const& GetCompileTrace() const override { return compiler->GetCompileTrace(); }

        castl::vector<ShaderCompileTargetResult> GetResults() const override
        {
            auto result = compiler->GetResults();
            if (result.size() != 1 || result[0].programs.empty()) throw std::runtime_error("Missing entry programs");
            CapturePrograms(result[0]);
            return result;
        }

        void CapturePrograms(ShaderCompileTargetResult& item) const
        {
            auto& entries = item.programs;
            if (!replacement.empty() && (entries.size() != 2 ||
                entries[0].entryPointName != "vert" || entries[1].entryPointName != "frag"))
                throw std::runtime_error("Expected vert then frag");
            for (size_t i = 0; i < entries.size(); ++i)
            {
                auto& entry = entries[i];
                if (i == 1 && !replacement.empty())
                {
                    auto invalid = Read(replacement);
                    entry.data.assign(invalid.begin(), invalid.end());
                }
                auto name = std::to_string(i) + "." + entry.entryPointName.c_str() + ".bin";
                Save(directory / name, {entry.data.data(), entry.data.size()});
                std::cout << "candidate " << name << " bytes=" << entry.data.size() << std::endl;
            }
        }
    };

    struct Manager final : IShaderCompilerManager
    {
        Capture capture;
        IShaderCompiler* AquireShaderCompiler() override { return &capture; }
        void ReturnShaderCompiler(IShaderCompiler*) override {}
        void InitializePoolSize(uint32_t) override {}
    };
}

int main(int argc, char** argv)
{
    try
    {
        if (argc == 4 && std::string_view(argv[1]) == "--lower")
        {
            auto bytes = shader_spirv::Lower(Read(argv[2]));
            shader_spirv::Validate(bytes);
            Save(argv[3], bytes);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--validate")
        {
            shader_spirv::Validate(Read(argv[2]));
            return 0;
        }
        if ((argc != 6 && argc != 7) || std::string_view(argv[1]) != "--capture")
            throw std::runtime_error("Expected --capture backend content assets capture-dir [second-program]");
        cacore::CAModuleManager modules;
        modules.AddModule("ShaderCompilerSlang");
        modules.LinkModules();
        auto* compiler = static_cast<cacore::IModuleManager&>(modules).GetInstance<IShaderCompilerManager>();
        HMODULE backend = LoadLibraryA(argv[2]);
        using Compile = bool (*)(IShaderCompilerManager*, char const*, char const*);
        auto publish = backend ? reinterpret_cast<Compile>(GetProcAddress(backend, "CompileShaderLibrary")) : nullptr;
        if (!publish || !compiler) throw std::runtime_error("Missing backend or compiler");
        Manager proxy;
        proxy.capture.compiler = compiler->AquireShaderCompilerShared();
        proxy.capture.directory = argv[5];
        fs::create_directories(proxy.capture.directory);
        if (argc == 7) proxy.capture.replacement = argv[6];
        bool ok = publish(&proxy, argv[3], argv[4]);
        FreeLibrary(backend);
        return ok ? 0 : 1;
    }
    catch (std::exception const& error)
    {
        std::cerr << error.what() << std::endl;
        return 2;
    }
}
