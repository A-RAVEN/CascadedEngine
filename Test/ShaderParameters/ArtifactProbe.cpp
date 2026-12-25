#include <CACore/CAModuleManager.h>
#include <Compiler.h>
#include <ShaderTargetLayoutCodec.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;
    using namespace ShaderCompilerSlang;
    using Target = EShaderTargetType;
    using Batch = std::vector<ShaderCompileArtifact>;
    using Names = std::vector<std::string>;
    using Macros = std::map<std::string, std::string>;
    const Names probeEntries{"vert", "frag"}, typedEntries{"newVert", "newFrag"};
    const Macros variant{{"S14_VARIANT", "17"}};

    void Require(bool ok, std::string const& message)
    {
        if (!ok) throw std::runtime_error(message);
    }

    std::string Read(fs::path const& path)
    {
        std::ifstream input(path, std::ios::binary);
        input.exceptions(std::ios::failbit | std::ios::badbit);
        return std::string(std::istreambuf_iterator<char>(input), {});
    }

    void Replace(std::string& text, std::string const& from, std::string const& to)
    {
        Require(text.find(from) != std::string::npos, "Missing fixture token " + from);
        for (size_t p = 0; (p = text.find(from, p)) != std::string::npos; p += to.size())
            text.replace(p, from.size(), to);
    }

    char const* Label(Target t)
    {
        return t == Target::eSpirV ? "spirv" : t == Target::eDXIL ? "dxil" : "hlsl";
    }

    void CheckCalls(ShaderCompileTrace const& trace, Target target, Names const& entries)
    {
        auto found = std::find_if(trace.targets.begin(), trace.targets.end(),
            [=](auto const& event) { return event.target == target; });
        Require(trace.links == 1 && found != trace.targets.end() && found->layoutCalls == 1 &&
            found->entryCalls == entries, std::string("Unexpected compile calls for ") + Label(target));
    }

    void CheckFailure(IShaderCompiler& compiler, std::string const& module, bool late)
    {
        std::string diagnostics = compiler.GetDiagnostics().c_str();
        std::cout << diagnostics;
        Require(compiler.HasError() && compiler.GetResults().empty(), "Failure leaked programs");
        Require(diagnostics.find(module) != std::string::npos &&
            diagnostics.find(late ? "target layout" : "error") != std::string::npos, "Missing module or failure reason");
        for (auto target : {Target::eSpirV, Target::eDXIL, Target::eHLSL})
        {
            if (target != (late ? Target::eSpirV : Target::eHLSL))
                Require(diagnostics.find(Label(target)) != std::string::npos, "Missing requested target in diagnostics");
            try { (void)compiler.GetTargetLayout(target); }
            catch (std::out_of_range const&) { continue; }
            throw std::runtime_error("Failure leaked a layout");
        }
        auto const& trace = compiler.GetCompileTrace();
        if (late)
        {
            Require(trace.targets.size() == 2, "Expected two target attempts");
            CheckCalls(trace, Target::eDXIL, probeEntries);
            CheckCalls(trace, Target::eHLSL, {});
        }
        else
            Require(trace.links == 0 && trace.targets.empty(), "Syntax error retained old trace");
    }

    void CheckPrograms(ShaderCompileTargetResult const& result, Names const& entries)
    {
        Require(result.programs.size() == 2 && result.shaderTypeFlags == (EShaderTypeMask::eVert | EShaderTypeMask::eFrag),
            "Expected vertex and fragment programs");
        for (size_t i = 0; i < entries.size(); ++i)
        {
            auto const& program = result.programs[i];
            Require(program.entryPointName == entries[i].c_str() &&
                program.shaderType == (i == 0 ? ECompileShaderType::eVert : ECompileShaderType::eFrag),
                "Wrong entry name or stage for " + entries[i]);
            auto const& bytes = program.data;
            Require(bytes.size() >= 4, "Missing program bytes");
            if (result.targetType != Target::eHLSL)
                Require(std::string_view(reinterpret_cast<char const*>(bytes.data()), 4) ==
                    (result.targetType == Target::eSpirV ? "\x03\x02\x23\x07" : "DXBC"), "Wrong program format");
            std::cout << Label(result.targetType) << " " << entries[i] << " bytes=" << bytes.size() << '\n';
        }
    }

    void CheckBindings(ShaderReflectionData const& reflection, bool spirv, bool typed)
    {
        using Resource = EShaderResourceType;
        std::map<std::string, std::pair<Resource, uint32_t>> expected;
        if (typed)
            expected = {{"newTexture", {Resource::eTexture, spirv ? 1u : 0u}},
                        {"weights", {Resource::eStructuredBuffer, spirv ? 2u : 3u}}};
        else
            expected = {{"objects", {Resource::eStructuredBuffer, 0}}, {"albedo", {Resource::eTexture, 1}},
                        {"linearSampler", {Resource::eSampler, spirv ? 2u : 0u}}};
        for (auto const& hierarchy : reflection.m_BindingInfo.m_BindingDataHierarchies)
            for (auto const& binding : hierarchy.m_Bindings)
            {
                std::string name = binding.m_Name.c_str();
                auto it = expected.find(name);
                Require(it != expected.end() && binding.m_ResourceType == it->second.first &&
                    binding.m_BindingID == it->second.second && binding.m_BindingSpace == 0 && binding.m_Usage.Valid(2) &&
                    binding.m_Usage.CoversForSync(0) && binding.m_Usage.CoversForSync(1) &&
                    binding.m_Usage.kind == EntryUsageKind::Exact && !binding.m_Usage.Contains(0) && binding.m_Usage.Contains(1),
                    "Unexpected binding or usage for " + name + " " + binding.m_Usage.Describe().c_str());
                expected.erase(it);
            }
        Require(expected.empty(), "Missing resource binding");
    }

    void CheckArtifact(ShaderCompileArtifact const& artifact, std::string const& module,
        Names const& entries, Macros const& macros)
    {
        auto const& result = artifact.result;
        auto const& layout = artifact.layout;
        auto const& json = artifact.parameterLayout;
        bool spirv = result.targetType == Target::eSpirV;
        bool typed = entries == typedEntries;
        Require(artifact.modules == Names{module} && artifact.macros == macros, "Wrong module or variant");
        Require(layout.target == Label(result.targetType) &&
            layout.entries == Names{"vertex:" + entries[0], "fragment:" + entries[1]}, "Wrong target layout entries");
        CheckPrograms(result, entries);
        CheckBindings(result.m_ReflectionData, spirv, typed);
        auto node = [&](std::string const& path) -> target_layout::Node const& {
            for (auto const& item : layout.nodes) if (item.path == path) return item;
            throw std::runtime_error("Missing node " + path);
        };
        auto contains = [&](std::string const& token) {
            Require(json.find(token) != std::string::npos, "Missing parameter projection " + token);
        };
        contains("\"name\":\"" + entries[0] + "\",\"stage\":\"vertex\"");
        contains("\"name\":\"" + entries[1] + "\",\"stage\":\"fragment\"");
        auto const& structs = result.m_ReflectionData.m_ShaderStructs;
        auto type = structs.find(cacore::NameHash(typed ? "TypedScene" : "ProbeParameters"));
        Require(type != structs.end() && type->second.m_ParameterLayoutKey != 0, "Missing runtime layout key");
        contains("\"layoutKey\":" + std::to_string(type->second.m_ParameterLayoutKey) + ",");
        if (typed)
        {
            Require(node("scene->.materials[].newTexture").name == "newTexture" &&
                json.find("\"albedo\"") == std::string::npos, "Stale texture");
            contains("\"name\":\"newTexture\"");
            return;
        }
        auto stride = spirv ? 160u : 140u;
        Require(node("probe->.objects").elementStride == stride, "Wrong buffer stride");
        contains("\"resource\":\"structuredBuffer\",\"elementStride\":" + std::to_string(stride) + ",");
        auto field = [&](std::string const& name, uint32_t offset) {
            auto const& offsets = node("probe->.objects[record]." + name).offsets;
            Require(std::any_of(offsets.begin(), offsets.end(), [=](auto const& o) {
                return o.category == "byte" && o.index == offset;
            }), "Wrong field offset for " + name);
            contains("\"name\":\"" + name + "\",\"offset\":" + std::to_string(offset) + ",");
        };
        field("axes", spirv ? 112 : 104);
        field("pair", spirv ? 144 : 128);
        contains("\"name\":\"albedo\"");
        contains("\"name\":\"linearSampler\"");
    }

    // Freeze the payload while the compiler still owns the source task.
    std::vector<unsigned char> Snapshot(Batch const& batch)
    {
        std::vector<unsigned char> bytes;
        for (auto const& a : batch)
        {
            cacore::codegen::CodeGenSerializer<ShaderCompileTargetResult>::serialize(a.result, bytes);
            target_layout::AppendLayouts(bytes, {{a.modules.at(0), a.layout}});
            bytes.insert(bytes.end(), a.parameterLayout.begin(), a.parameterLayout.end());
        }
        return bytes;
    }
}

int main(int argc, char** argv)
{
    try
    {
        Require(argc == 3, "ShaderArtifactProbe <Typed directory> <work directory>");
        auto shaders = fs::canonical(argv[1]) / "Shaders/Test";
        auto probe = Read(shaders / "Probe.slang");
        auto typed = Read(shaders / "Typed.slang");
        Replace(typed, "vert(", "newVert(");
        Replace(typed, "frag(", "newFrag(");
        Replace(typed, "albedo", "newTexture");
        fs::create_directories(argv[2]);
        auto path = fs::canonical(argv[2]) / "S14ArtifactProbe.slang";
        auto module = path.generic_string();
        cacore::CAModuleManager modules;
        modules.AddModule("ShaderCompilerSlang");
        modules.LinkModules();
        auto* pool = static_cast<cacore::IModuleManager&>(modules).GetInstance<IShaderCompilerManager>();
        Require(pool != nullptr, "Missing shader compiler manager");
        IShaderCompiler* first = nullptr;
        auto task = [&](char const* label, std::string const& source, std::initializer_list<Target> targets,
                        Macros const& macros, auto run) {
            std::ofstream output(path, std::ios::binary);
            output.exceptions(std::ios::badbit | std::ios::failbit);
            output << source;
            output.close();
            auto compiler = pool->AquireShaderCompilerShared();
            if (!first) first = compiler.get();
            Require(first && first == compiler.get(), "Compiler instance changed");
            std::cout << label << " compiler=" << first << " module=" << module;
            compiler->BeginCompileTask();
            struct End { IShaderCompiler* p; ~End() { p->EndCompileTask(); } } end{first};
            compiler->AddInlcudePath(path.parent_path().generic_string().c_str());
            compiler->AddSourceFile(module.c_str());
            for (auto target : targets) { compiler->SetTarget(target); std::cout << " " << Label(target); }
            for (auto const& [name, value] : macros)
            {
                compiler->SetMacro(name.c_str(), value.c_str());
                std::cout << " " << name << "=" << value;
            }
            std::cout << std::endl;
            run(*compiler);
            auto const& trace = compiler->GetCompileTrace();
            std::cout << "links=" << trace.links;
            for (auto const& event : trace.targets)
            {
                std::cout << " " << Label(event.target) << " layouts=" << event.layoutCalls << " entries=";
                for (auto const& name : event.entryCalls) std::cout << name << ",";
            }
            std::cout << std::endl;
        };

        auto dual = {Target::eSpirV, Target::eDXIL};
        auto combined = [&](IShaderCompiler& compiler, Names const& entries, Macros const& macros) {
            auto result = compiler.CompileArtifacts(ShaderCompileMode::Combined);
            Require(!compiler.HasError() && compiler.GetDiagnostics().empty(), compiler.GetDiagnostics().c_str());
            auto const& trace = compiler.GetCompileTrace();
            Require(trace.targets.size() == 2 && result.size() == 2, "Missing target");
            for (auto target : dual)
            {
                CheckCalls(trace, target, entries);
                auto found = std::find_if(result.begin(), result.end(),
                    [=](auto const& a) { return a.result.targetType == target; });
                Require(found != result.end(), "Missing artifact");
                CheckArtifact(*found, module, entries, macros);
            }
            return result;
        };
        Batch a;
        std::vector<unsigned char> saved;
        task("A", probe, dual, variant, [&](IShaderCompiler& compiler) {
            a = combined(compiler, probeEntries, variant);
            saved = Snapshot(a);
        });
        task("B", "broken shader {", dual, {}, [&](IShaderCompiler& compiler) {
            Require(compiler.CompileArtifacts(ShaderCompileMode::Combined).empty(), "Syntax error published artifacts");
            CheckFailure(compiler, module, false);
        });
        Require(saved == Snapshot(a), "B changed A");
        task("C", typed, dual, {}, [&](IShaderCompiler& compiler) { combined(compiler, typedEntries, {}); });
        Require(saved == Snapshot(a), "C changed A");
        task("repeated", probe, {Target::eSpirV, Target::eSpirV, Target::eDXIL}, variant, [&](IShaderCompiler& compiler) {
            auto previous = combined(compiler, probeEntries, variant);
            auto original = Snapshot(previous);
            auto const& borrowed = compiler.GetTargetLayout(Target::eSpirV);
            auto names = borrowed.entries;
            bool rejected = false;
            try { (void)compiler.CompileLayout(); }
            catch (std::runtime_error const& e) { rejected = std::string(e.what()).find("one reflection target") != std::string::npos; }
            auto const& failed = compiler.GetCompileTrace();
            Require(rejected && compiler.HasError() && compiler.GetResults().empty() &&
                failed.links == 0 && failed.targets.empty(), "Stale results after rejected layout request");
            for (auto target : dual)
            {
                try { (void)compiler.GetTargetLayout(target); }
                catch (std::out_of_range const&) { continue; }
                throw std::runtime_error("Stale layout after rejected request");
            }
            Require(borrowed.entries == names, "Borrow expired on failure");
            auto projections = compiler.CompileArtifacts(ShaderCompileMode::Parameters);
            Require(!compiler.HasError() && compiler.GetDiagnostics().empty() && projections.size() == 2 &&
                compiler.GetCompileTrace().targets.size() == 2, "Parameter retry failed");
            for (size_t i = 0; i < projections.size(); ++i)
            {
                auto const& p = projections[i];
                CheckCalls(compiler.GetCompileTrace(), previous[i].result.targetType, probeEntries);
                Require(p.layout.target == previous[i].layout.target && p.parameterLayout == previous[i].parameterLayout,
                    "Parameter retry changed projection");
            }
            Require(borrowed.entries == names && Snapshot(previous) == original, "Retry invalidated earlier data");
        });
        task("late", probe, {Target::eDXIL, Target::eHLSL}, {}, [&](IShaderCompiler& compiler) {
            Require(compiler.CompileArtifacts(ShaderCompileMode::Combined).empty(), "Published a partial batch");
            CheckFailure(compiler, module, true);
        });
        auto guarded = "#if S14_VARIANT != 17\n#error Missing variant\n#endif\n" + probe;
        task("macro", guarded, dual, variant, [&](IShaderCompiler& compiler) { combined(compiler, probeEntries, variant); });
        task("Compile", probe, {Target::eHLSL}, {}, [](IShaderCompiler& compiler) {
            compiler.Compile();
            Require(!compiler.HasError(), compiler.GetDiagnostics().c_str());
            auto results = compiler.GetResults();
            Require(results.size() == 1 && results[0].targetType == Target::eHLSL, "Missing HLSL result");
            CheckPrograms(results[0], probeEntries);
            CheckCalls(compiler.GetCompileTrace(), Target::eHLSL, probeEntries);
        });
        task("CompileLayout", probe, {Target::eHLSL}, {}, [](IShaderCompiler& compiler) {
            auto json = compiler.CompileLayout();
            Require(!compiler.HasError() && json.find("\"ProbeParameters\"") != std::string::npos, "Missing HLSL JSON");
            CheckCalls(compiler.GetCompileTrace(), Target::eHLSL, probeEntries);
        });
        for (auto const& artifact : a) CheckArtifact(artifact, module, probeEntries, variant);
        Require(saved == Snapshot(a), "Reusing the compiler changed A");
        std::cout << "A retained programs, reflection, target layouts and parameter projections" << std::endl;
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
