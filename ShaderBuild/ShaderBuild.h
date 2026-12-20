#pragma once
#include <Compiler.h>
#include <filesystem>
#include <functional>
#include <set>

namespace shader_build
{
    using Target = ShaderCompilerSlang::EShaderTargetType;
    using Artifact = ShaderCompilerSlang::ShaderCompileArtifact;
    using Trace = ShaderCompilerSlang::ShaderCompileTrace;
    using Path = std::filesystem::path;

    struct Report
    {
        Target target;
        std::string module, key, reason, toolchain;
        bool hit = false;
        Trace trace;
    };

    struct Request
    {
        Path root;
        std::vector<Target> targets;
        // Empty selects all .slang files. Explicit names are relative to root.
        std::vector<Path> modules;
        std::vector<Path> includes;
        std::map<std::string, std::string> macros;
        std::set<std::string> parameters;
        bool runtime = true;
        std::string library = "Project";
        Path cache; // Empty disables persistent reuse.
        std::function<void(Report const&)> report;
    };

    struct Module
    {
        std::string name;
        Artifact artifact;
        Trace trace;
    };
    struct Library
    {
        Path root;
        Target target;
        std::string name;
        std::map<std::string, std::string> macros;
        std::vector<Module> modules;
        // Cache/report builds follow live inputs. Standalone snapshots can be assembled offline.
        bool verifyInputs = false;
        bool allModules = false;
    };

    // One library per requested target. No dependency on a device or an assembler.
    std::vector<Library> Compile(ShaderCompilerSlang::IShaderCompilerManager&, Request const&);
    void Validate(Library const&, Target expected);
    void VerifyDependencies(Library const&);
    char const* Label(Target);

    // The caller keeps the exporting module loaded until assembly completes.
    using Assemble = void (*)(Library const&, Path const& file);
    using GetAssembler = Assemble (*)();
    struct Output
    {
        Library const& library;
        Path file;
        std::function<void(Library const&, Path const&)> assemble;
    };
    // Validate all candidates before installing any payload or sibling manifest.
    void Publish(std::vector<Output> const&);
}
