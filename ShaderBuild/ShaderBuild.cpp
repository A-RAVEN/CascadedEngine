#include "ShaderBuild.h"
#include <ShaderLibraryMount.h>
#include <ShaderStageName.h>
#include <Windows.h>
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace shader_build
{
    namespace fs = std::filesystem;
    using namespace ShaderCompilerSlang;

    char const* Label(Target target)
    {
        if (target == Target::eSpirV) return "spirv";
        if (target == Target::eDXIL) return "dxil";
        throw std::invalid_argument("Unsupported shader build target");
    }

    namespace
    {
        // Keep the historical Windows directory order even for explicit selections.
        struct ModuleOrder
        {
            bool operator()(Path const& a, Path const& b) const
            {
                return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                    [](Path const& x, Path const& y) {
                        return CompareStringOrdinal(x.c_str(), -1, y.c_str(), -1, TRUE) == CSTR_LESS_THAN;
                    });
            }
        };

        bool RelativeModule(Path const& name)
        {
            return !name.empty() && !name.has_root_path() && *name.begin() != ".." &&
                name.extension() == ".slang" && name.lexically_normal() == name;
        }

        std::set<Path, ModuleOrder> Discover(Path const& root, std::vector<Path> const& selection)
        {
            std::set<Path, ModuleOrder> names;
            auto add = [&](Path const& path) {
                auto file = fs::canonical(root / path);
                auto name = file.lexically_relative(root);
                if (path.has_root_path() || !RelativeModule(name) || !fs::is_regular_file(file))
                    throw std::runtime_error("Expected a .slang file within the content root: " + path.string());
                if (!names.insert(name).second)
                    throw std::runtime_error("Duplicate shader module: " + name.generic_string());
            };
            if (selection.empty())
            {
                for (auto const& file : fs::recursive_directory_iterator(root))
                    if (file.is_regular_file() && file.path().extension() == ".slang")
                        add(file.path().lexically_relative(root));
            }
            else for (auto const& path : selection) add(path);
            return names;
        }

        Module CompileOne(IShaderCompilerManager& manager, Request const& request,
            Library const& library, std::string const& name, ShaderCompileMode mode)
        {
            auto compiler = manager.AquireShaderCompilerShared();
            if (!compiler) throw std::runtime_error("No shader compiler available");
            compiler->BeginCompileTask();
            struct End { IShaderCompiler& task; ~End() { task.EndCompileTask(); } } end{*compiler};
            compiler->AddInlcudePath(library.root.generic_string().c_str());
            for (auto const& path : request.includes)
                compiler->AddInlcudePath((library.root / path).lexically_normal().generic_string().c_str());
            for (auto const& [key, value] : library.macros) compiler->SetMacro(key.c_str(), value.c_str());
            compiler->AddSourceFile((library.root / name).generic_string().c_str());
            compiler->EnableDebugInfo();
            compiler->SetTarget(library.target);
            auto artifacts = compiler->CompileArtifacts(mode);
            auto trace = compiler->GetCompileTrace();
            std::cout << "ShaderBuild compile " << Label(library.target) << " " << name << " links=" << trace.links;
            for (auto const& [key, value] : library.macros) std::cout << " " << key << "=" << value;
            for (auto const& event : trace.targets)
                std::cout << " layouts=" << event.layoutCalls << " entries=" << event.entryCalls.size();
            std::cout << std::endl;
            if (compiler->HasError() || artifacts.size() != 1)
                throw std::runtime_error(name + " (" + Label(library.target) + "): " + compiler->GetDiagnostics().c_str());
            return {name, std::move(artifacts.front()), std::move(trace)};
        }
    }

    std::vector<Library> Compile(IShaderCompilerManager& manager, Request const& request)
    {
        if (request.library.empty() || request.targets.empty())
            throw std::invalid_argument("Expected a library and shader targets");
        auto root = fs::canonical(request.root);
        auto names = Discover(root, request.modules);
        auto macros = request.macros;
        std::erase_if(macros, [](auto const& entry) { return entry.second.empty(); });
        auto pending = request.parameters;
        for (auto const& name : names) pending.erase(name.generic_string());
        if (!pending.empty()) throw std::runtime_error("Unknown shader module: " + *pending.begin());
        std::vector<Library> result;
        std::set<Target> targets;
        for (auto target : request.targets)
        {
            Label(target);
            if (!targets.insert(target).second) continue;
            Library lib{root, target, request.library, macros};
            for (auto const& name : names)
            {
                auto id = name.generic_string();
                auto mode = !request.runtime ? ShaderCompileMode::Parameters :
                    request.parameters.contains(id) ? ShaderCompileMode::Combined : ShaderCompileMode::Runtime;
                lib.modules.push_back(CompileOne(manager, request, lib, id, mode));
            }
            if (request.runtime && !lib.modules.empty()) Validate(lib, target);
            result.push_back(std::move(lib));
        }
        return result;
    }

    void Validate(Library const& library, Target expected)
    {
        if (library.target != expected || library.modules.empty())
            throw std::runtime_error(std::string("Wrong or empty shader library for ") + Label(expected));
        std::set<Path, ModuleOrder> seen;
        for (auto const& module : library.modules)
        {
            auto const& item = module.artifact;
            auto const& name = module.name;
            if (!RelativeModule(name) || Path(name).generic_string() != name || !seen.insert(name).second)
                throw std::runtime_error("Invalid or duplicate shader module: " + name);
            if (item.modules.size() != 1 || item.modules.front() != (library.root / name).generic_string() ||
                item.macros != library.macros)
                throw std::runtime_error(name + ": shader source or variant mismatch");
            if (item.result.targetType != expected || item.layout.target != Label(expected))
                throw std::runtime_error(name + ": shader target mismatch for " + Label(expected));
            std::set<std::string> entries(item.layout.entries.begin(), item.layout.entries.end());
            if (entries.empty() || entries.size() != item.layout.entries.size())
                throw std::runtime_error(name + ": invalid shader layout entries");
            for (auto const& program : item.result.programs)
            {
                auto key = graphics_backend::ShaderStageName(program.shaderType) + ":" + program.entryPointName.c_str();
                if (program.data.empty() || !entries.erase(key))
                    throw std::runtime_error(name + ": invalid shader entry " + key);
            }
            if (!entries.empty()) throw std::runtime_error(name + ": missing shader entry " + *entries.begin());
        }
    }

    namespace
    {
        struct Staging
        {
            Path root;
            explicit Staging(Path const& manifest)
            {
                fs::create_directories(manifest.parent_path());
                root = manifest.parent_path() / (manifest.filename().string() + ".staging");
                if (!fs::create_directory(root)) throw std::runtime_error("Shader publication busy: " + root.string());
            }
            bool preserve = false;
            ~Staging()
            {
                std::error_code ec;
                if (!preserve) fs::remove_all(root, ec);
            }
        };

        struct Replacement
        {
            Path source, destination, backup;
            bool existing = false;

            void Prepare()
            {
                if (!fs::is_regular_file(source))
                    throw std::runtime_error("Assembler did not produce " + source.string());
                fs::create_directories(destination.parent_path());
                if ((existing = fs::exists(destination))) fs::copy_file(destination, backup);
            }
            void Install()
            {
                std::error_code ec;
                fs::rename(source, destination, ec);
                if (ec) throw std::runtime_error("Cannot install " + destination.string() + ": " + ec.message());
            }
            bool Restore() const
            {
                std::error_code ec;
                if (existing) fs::rename(backup, destination, ec);
                else fs::remove(destination, ec);
                return !ec;
            }
        };
    }

    void Publish(std::vector<Output> const& outputs)
    {
        using graphics_backend::ShaderManifestPath;
        std::vector<std::unique_ptr<Staging>> stages;
        std::vector<Replacement> files;
        for (auto const& output : outputs)
        {
            auto file = fs::absolute(output.file).lexically_normal();
            auto manifest = ShaderManifestPath(file);
            auto& stage = stages.emplace_back(std::make_unique<Staging>(manifest));
            auto candidate = stage->root / "assets" / file.filename();
            try
            {
                output.assemble(output.library, candidate);
            }
            catch (std::exception const& error)
            {
                throw std::runtime_error(file.string() + ": " + error.what());
            }
            files.push_back({candidate, file, stage->root / "old-library"});
            files.push_back({ShaderManifestPath(candidate), manifest, stage->root / "old-manifest"});
        }
        for (auto& file : files) file.Prepare();
        size_t installed = 0;
        try
        {
            for (; installed < files.size(); ++installed) files[installed].Install();
        }
        catch (std::exception const& error)
        {
            std::string failures;
            std::cerr << "ShaderBuild rollback installed=" << installed << " " << error.what() << std::endl;
            while (installed)
            {
                auto const& file = files[--installed];
                if (!file.Restore())
                {
                    stages[installed / 2]->preserve = true;
                    failures += " " + file.destination.string();
                }
            }
            if (!failures.empty())
                throw std::runtime_error(std::string(error.what()) + "; rollback failed, retained staging for" + failures);
            throw;
        }
    }
}
