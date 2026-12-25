#include "Cache.h"
#include <sha256.h>
#include <ShaderLibraryMount.h>
#include <ShaderStageName.h>
#include <ShaderEntryValidation.h>
#include <ShaderLayoutContract.h>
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
            Library const& library, std::string const& name, ShaderCompileMode mode, Trace& trace)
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
            trace = compiler->GetCompileTrace();
            std::cout << "ShaderBuild compile " << Label(library.target) << " " << name << " links=" << trace.links;
            for (auto const& [key, value] : library.macros) std::cout << " " << key << "=" << value;
            for (auto const& event : trace.targets)
                std::cout << " layouts=" << event.layoutCalls << " entries=" << event.entryCalls.size();
            std::cout << std::endl;
            if (compiler->HasError() || artifacts.size() != 1)
                throw std::runtime_error(name + " (" + Label(library.target) + "): " + compiler->GetDiagnostics().c_str());
            return {name, std::move(artifacts.front()), trace};
        }

        std::string Identity(Request const& request, Library const& library, std::string const& name,
            ShaderCompileMode mode, std::string const& toolchain)
        {
            SHA256 hash;
            auto field = [&](std::string const& value) {
                auto size = std::to_string(value.size()) + ":";
                hash.add(size.data(), size.size());
                hash.add(value.data(), value.size());
            };
            field("shader-build-v3");
            field(toolchain);
            field(fs::current_path().generic_string());
            field(library.root.generic_string());
            field(name);
            field(Label(library.target));
            field(std::to_string(static_cast<int>(mode)));
            field(std::to_string(request.includes.size()));
            for (auto const& path : request.includes)
                field((library.root / path).lexically_normal().generic_string());
            for (auto const& [macro, value] : library.macros)
            {
                field(macro);
                field(value);
            }
            return hash.getHash();
        }

        void ValidateRuntime(Artifact const& item, std::string const& name)
        {
            std::set<std::string> entries(item.layout.entries.begin(), item.layout.entries.end());
            if (entries.empty() || entries.size() != item.layout.entries.size())
                throw std::runtime_error(name + ": invalid shader layout entries");
            size_t index = 0;
            for (auto const& program : item.result.programs)
            {
                auto key = graphics_backend::ShaderStageName(program.shaderType) + ":" + program.entryPointName.c_str();
                if (program.data.empty() || !entries.erase(key) || item.layout.entries.at(index++) != key)
                    throw std::runtime_error(name + ": invalid shader entry " + key);
            }
            if (!entries.empty()) throw std::runtime_error(name + ": missing shader entry " + *entries.begin());
            target_layout::Validate(item.layout, name);
            auto ranges = graphics_backend::UsesShaderBindings(item.layout)
                ? graphics_backend::DescribeShaderBindings(item.layout) : graphics_backend::ShaderBindingPlan{};
            graphics_backend::ValidateShaderEntries(item.result.m_ReflectionData.m_BindingInfo, index, ranges);
        }

        bool ValidCachedResult(Artifact const& item, std::string const& name, std::string& reason)
        {
            try { ValidateRuntime(item, name); }
            catch (std::exception const& error)
            {
                reason = error.what();
                return false;
            }
            return true;
        }

        Module Resolve(IShaderCompilerManager& manager, Request const& request, Library const& library,
            std::string const& name, ShaderCompileMode mode, std::string const& toolchain)
        {
            Report event{library.target, name, Identity(request, library, name, mode, toolchain), "disabled", toolchain};
            bool reusable = !request.cache.empty() && !toolchain.empty();
            Module output;
            if (reusable && cache::Read(request.cache, event.key, output, event.reason))
            {
                auto const& item = output.artifact;
                if (output.name == name && item.result.targetType == library.target &&
                    item.layout.target == Label(library.target) && item.macros == library.macros &&
                    item.modules == std::vector<std::string>{(library.root / name).generic_string()} &&
                    (mode == ShaderCompileMode::Runtime) == item.parameterLayout.empty() &&
                    (mode == ShaderCompileMode::Parameters) == item.result.programs.empty() &&
                    (mode == ShaderCompileMode::Parameters || ValidCachedResult(item, name, event.reason)))
                {
                    event.hit = true;
                    event.reason = "hit";
                    event.trace = output.trace;
                    if (request.report) request.report(event);
                    std::cout << "ShaderBuild hit " << Label(library.target) << " " << name << std::endl;
                    return output;
                }
                if (event.reason.empty()) event.reason = "cached artifact mismatch";
            }
            if (!request.cache.empty() && toolchain.empty()) event.reason = "unknown toolchain";
            try
            {
                output = CompileOne(manager, request, library, name, mode, event.trace);
                if (mode != ShaderCompileMode::Parameters) ValidateRuntime(output.artifact, name);
                if (!event.trace.uncacheable.empty())
                    event.reason = event.trace.uncacheable;
                else if (reusable)
                    cache::Store(request.cache, event.key, output);
            }
            catch (std::exception const& error)
            {
                event.reason = "failed: " + std::string(error.what());
                if (request.report) request.report(event);
                throw;
            }
            if (request.report) request.report(event);
            return output;
        }
    }

    void VerifyDependencies(Library const& library)
    {
        // New independent modules have no entry in any compiler dependency trace.
        if (library.allModules)
        {
            auto current = Discover(library.root, {});
            if (!std::equal(current.begin(), current.end(), library.modules.begin(), library.modules.end(),
                [](Path const& name, Module const& module) { return name.generic_string() == module.name; }))
                throw std::runtime_error(std::string(Label(library.target)) + " " + library.root.generic_string() +
                    ": input changed: module set changed");
        }
        for (auto const& module : library.modules)
        {
            auto reason = cache::Changed(module.trace);
            if (!reason.empty()) throw std::runtime_error(std::string(Label(library.target)) + " " + module.name + ": input changed: " + reason);
        }
    }

    std::vector<Library> Compile(IShaderCompilerManager& manager, Request const& request)
    {
        if (request.library.empty() || request.targets.empty())
            throw std::invalid_argument("Expected a library and shader targets");
        auto root = fs::canonical(request.root);
        if (!request.cache.empty())
        {
            auto directory = fs::weakly_canonical(fs::absolute(request.cache));
            for (; !directory.empty(); directory = directory.parent_path())
            {
                if (fs::exists(directory) && fs::equivalent(root, directory))
                    throw std::invalid_argument("Shader cache must be outside the shader source tree");
                if (directory == directory.root_path()) break;
            }
        }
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
            auto toolchain = request.cache.empty() ? std::string{} : manager.CompilerIdentity(target);
            for (auto const& name : names)
            {
                auto id = name.generic_string();
                auto mode = !request.runtime ? ShaderCompileMode::Parameters :
                    request.parameters.contains(id) ? ShaderCompileMode::Combined : ShaderCompileMode::Runtime;
                lib.modules.push_back(Resolve(manager, request, lib, id, mode, toolchain));
            }
            if (request.runtime && !lib.modules.empty()) Validate(lib, target);
            lib.verifyInputs = !request.cache.empty() || request.report;
            lib.allModules = request.modules.empty();
            result.push_back(std::move(lib));
        }
        for (auto const& library : result)
            if (library.verifyInputs) VerifyDependencies(library);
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
            ValidateRuntime(item, name);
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
        auto verify = [&] {
            for (auto const& output : outputs)
                if (output.library.verifyInputs) VerifyDependencies(output.library);
        };
        verify();
        size_t installed = 0;
        try
        {
            for (; installed < files.size(); ++installed) files[installed].Install();
            verify();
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
