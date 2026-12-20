// Offline host. Proxy the public compiler contract to capture the exact entry
// programs seen by the real importer, or replace one after normal lowering.
#include <CACore/CAModuleManager.h>
#include <Compiler.h>
#include <ShaderBuild.h>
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
        fs::path directory, replacement, staleSource;
        unsigned compiles = 0;
        unsigned linksBeforeEdit = 0;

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
            ++compiles;
            auto items = compiler->CompileArtifacts(mode);
            if (staleSource.empty())
            {
                for (auto& item : items) CapturePrograms(item.result);
                return items;
            }
            auto const& trace = compiler->GetCompileTrace();
            if (compiler->HasError() || items.size() != 1 || items.front().result.targetType != EShaderTargetType::eSpirV ||
                items.front().result.programs.empty() || items.front().result.programs.front().data.empty() ||
                trace.links != 1 || !trace.uncacheable.empty())
                throw std::runtime_error("Expected a cacheable SPIR-V program before editing: " +
                    trace.uncacheable + " " + compiler->GetDiagnostics().c_str());
            // Compiler bytes and trace are complete, but ShaderBuild has not seen either yet.
            std::ofstream out(staleSource, std::ios::app);
            out.exceptions(std::ios::badbit | std::ios::failbit);
            out << "\n// stale probe after code generation\n";
            out.close();
            linksBeforeEdit = trace.links;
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
        IShaderCompilerManager& real;
        Capture capture;
        explicit Manager(IShaderCompilerManager& manager) : real(manager)
        {
            capture.compiler = real.AquireShaderCompilerShared();
            if (!capture.compiler) throw std::runtime_error("No compiler available");
        }
        std::string CompilerIdentity(EShaderTargetType target) override { return real.CompilerIdentity(target); }
        IShaderCompiler* AquireShaderCompiler() override { return &capture; }
        void ReturnShaderCompiler(IShaderCompiler*) override {}
        void InitializePoolSize(uint32_t) override {}
    };

    int Stale(Manager& proxy, fs::path const& root, fs::path const& cache)
    {
        if (!root.is_absolute() || !cache.is_absolute() || !fs::is_regular_file(root / "Probe.slang"))
            throw std::runtime_error("Expected --stale absolute-source-root-with-Probe.slang absolute-cache");
        proxy.capture.staleSource = root / "Probe.slang";
        try
        {
            shader_build::Compile(proxy, {.root = root, .targets = {shader_build::Target::eSpirV}, .cache = cache});
        }
        catch (std::exception const& error)
        {
            if (proxy.capture.compiles != 1 || proxy.capture.linksBeforeEdit != 1 ||
                std::string_view(error.what()).find("changed") == std::string_view::npos)
                throw;
            std::cout << "stale rejected compiles=" << proxy.capture.compiles << " links=" << proxy.capture.linksBeforeEdit
                      << " " << error.what() << std::endl;
            return 0;
        }
        throw std::runtime_error("Expected rejection of stale Probe.slang");
    }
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
        bool stale = argc == 4 && std::string_view(argv[1]) == "--stale";
        if (!stale && ((argc != 6 && argc != 7) || std::string_view(argv[1]) != "--capture"))
            throw std::runtime_error("Expected --capture backend content assets capture-dir [second-program] "
                "or --stale absolute-source-root absolute-cache");
        cacore::CAModuleManager modules;
        modules.AddModule("ShaderCompilerSlang");
        modules.LinkModules();
        auto* compiler = static_cast<cacore::IModuleManager&>(modules).GetInstance<IShaderCompilerManager>();
        if (!compiler) throw std::runtime_error("Missing shader compiler");
        Manager proxy(*compiler);
        if (stale) return Stale(proxy, argv[2], argv[3]);
        HMODULE backend = LoadLibraryA(argv[2]);
        using Compile = bool (*)(IShaderCompilerManager*, char const*, char const*);
        auto publish = backend ? reinterpret_cast<Compile>(GetProcAddress(backend, "CompileShaderLibrary")) : nullptr;
        if (!publish) throw std::runtime_error("Missing backend");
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
