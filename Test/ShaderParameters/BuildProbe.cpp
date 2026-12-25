#include <CACore/CAModuleManager.h>
#include <ShaderBuild.h>
#include <ShaderBindings.h>
#include <ShaderLibraryMount.h>
#include <Windows.h>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string_view>

namespace
{
    namespace fs = std::filesystem;
    using namespace shader_build;
    using graphics_backend::ShaderManifestPath;
    using ShaderCompilerSlang::IShaderCompilerManager;
    using Batch = std::vector<Library>;
    using Files = std::map<Path, std::string>;
    constexpr auto vk = Target::eSpirV, dx = Target::eDXIL;
    constexpr auto vkFile = "VulkanShaderLibrary.shLib", dxFile = "D3D12ShaderLibrary.shLib";
    constexpr auto vkDll = L"VulkanRenderBackend.dll", dxDll = L"D3D12RenderBackend.dll";
    // Comparing whole paths or comparing case-sensitively would put A.slang first.
    const std::vector<Path> names{"Shaders/a/Z.slang", "Shaders/A.slang"};
    const std::map<std::string, std::string> variant{{"S15_VARIANT", "17"}};

    void Require(bool ok, std::string const& message)
    {
        if (!ok) throw std::runtime_error(message);
    }

    void Reject(std::string const& reason, auto attempt)
    {
        try { attempt(); }
        catch (std::runtime_error const& e)
        {
            std::string error = e.what();
            Require(error.find(reason) != error.npos && error.find("rollback failed") == error.npos,
                "Expected '" + reason + "', got " + error);
            std::cout << "Rejected: " << error << std::endl;
            return;
        }
        throw std::runtime_error("Expected rejection: " + reason);
    }

    std::string Read(Path const& file)
    {
        std::ifstream in(file, std::ios::binary);
        in.exceptions(std::ios::badbit | std::ios::failbit);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }

    void WriteFixture(Path const& root, Path const& module, Path const& source)
    {
        auto file = root / module;
        fs::create_directories(file.parent_path());
        std::ofstream out(file, std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << "#if S15_VARIANT != 17\n#error Missing variant\n#endif\n" << Read(source);
        out.close();
    }

    void CheckLoaded(bool vulkan, bool d3d12)
    {
        bool hasVk = GetModuleHandleW(vkDll) != nullptr, hasDx = GetModuleHandleW(dxDll) != nullptr;
        std::cout << "Loaded Vulkan=" << hasVk << " D3D12=" << hasDx << std::endl;
        Require(hasVk == vulkan && hasDx == d3d12, "Unexpected backend DLLs");
    }

    struct Backend
    {
        HMODULE handle = nullptr;
        ~Backend() { if (handle) FreeLibrary(handle); }
        Assemble Load(wchar_t const* name)
        {
            wchar_t exe[32768];
            auto length = GetModuleFileNameW(nullptr, exe, std::size(exe));
            Require(length && length < std::size(exe), "Cannot locate executable");
            auto path = Path(exe).parent_path() / name;
            handle = LoadLibraryW(path.c_str());
            Require(handle != nullptr, "Cannot load " + path.string());
            auto get = reinterpret_cast<GetAssembler>(GetProcAddress(handle, "GetShaderLibraryAssembler"));
            auto assemble = get ? get() : nullptr;
            Require(assemble != nullptr, "Missing assembler in " + path.string());
            return assemble;
        }
    };

    Batch CheckedCompile(IShaderCompilerManager& manager, Request const& request, bool typedFirst)
    {
        auto libraries = Compile(manager, request);
        CheckLoaded(false, false);
        Require(libraries.size() == request.targets.size(), "Wrong target count");
        for (size_t i = 0; i < libraries.size(); ++i)
        {
            auto const& lib = libraries[i];
            Require(lib.root == request.root && lib.name == request.library && lib.target == request.targets[i] &&
                lib.macros == variant && lib.modules.size() == request.modules.size(), "Wrong library identity");
            for (size_t j = 0; j < lib.modules.size(); ++j)
            {
                auto const& [name, item, trace] = lib.modules[j];
                auto path = (request.root / names.at(j)).generic_string();
                Require(name == names[j].generic_string() && item.modules == std::vector<std::string>{path} &&
                    item.macros == variant, "Wrong order, source or macros for " + path);
                Require(trace.links == 1 && trace.targets.size() == 1, "Unexpected compile count for " + path);
                auto const& event = trace.targets.front();
                Require(event.target == lib.target && event.layoutCalls == 1 &&
                    event.entryCalls == std::vector<std::string>{"vert", "frag"}, "Unexpected compile trace for " + path);
                auto const& programs = item.result.programs;
                Require(item.result.targetType == lib.target && item.layout.target == (lib.target == vk ? "spirv" : "dxil") &&
                    item.layout.entries == std::vector<std::string>{"vertex:vert", "fragment:frag"} &&
                    programs.size() == 2 && programs[0].entryPointName == "vert" && programs[1].entryPointName == "frag",
                    "Unexpected target or entries for " + path);
                auto type = (j == 0) == typedFirst ? "TypedScene" : "ProbeParameters";
                Require(std::any_of(item.layout.nodes.begin(), item.layout.nodes.end(),
                    [type](auto const& node) { return node.typeName == type; }), "Wrong source contents for " + path);
                std::cout << path << " " << type << " " << Label(event.target) << " links=" << trace.links
                    << " layouts=" << event.layoutCalls << " entries=" << event.entryCalls[0] << "," << event.entryCalls[1]
                    << " S15_VARIANT=" << item.macros.at("S15_VARIANT") << std::endl;
            }
        }
        return libraries;
    }

    // Include files left in candidate directories as well as installed payloads and sidecars.
    Files Snapshot(Path const& output)
    {
        Files files;
        for (auto const& entry : fs::recursive_directory_iterator(output.parent_path()))
            if (entry.is_regular_file())
                files.emplace(entry.path().lexically_relative(output.parent_path()), Read(entry.path()));
        return files;
    }

    Files Build(Path const& output, Batch const& libs, Assemble vulkan, Assemble d3d12)
    {
        std::vector<Output> outputs;
        for (auto const& lib : libs)
            outputs.push_back({lib, output / (lib.target == vk ? vkFile : dxFile), lib.target == vk ? vulkan : d3d12});
        Publish(outputs);
        auto files = Snapshot(output);
        Require(files.size() == 2 * libs.size(), "Unexpected output files or leftover candidates");
        for (auto const& item : outputs)
            for (auto const& path : {item.file, ShaderManifestPath(item.file)})
                Require(!files.at(path.lexically_relative(output.parent_path())).empty(), "Empty " + path.string());
        return files;
    }

    void CheckRejections(Path const& output, Batch const& b, Assemble vulkan, Assemble d3d12, Files const& a)
    {
        auto reject = [&](std::string const& reason, auto mutate) {
            bool staged = false;
            auto first = [&](Library const& lib, Path const& file) {
                vulkan(lib, file);
                staged = fs::file_size(file) && fs::file_size(ShaderManifestPath(file));
            };
            auto second = [&](Library const& lib, Path const& file) {
                Require(staged, "Vulkan candidate missing before D3D12");
                auto bad = lib;
                mutate(bad.modules.front().artifact);
                d3d12(bad, file);
            };
            Reject(b[1].modules.front().name + ": " + reason, [&] {
                Publish({{b[0], output / vkFile, first}, {b[1], output / dxFile, second}});
            });
            Require(staged && Snapshot(output) == a, "Failed assembly damaged A or left candidates");
        };
        reject("shader source or variant mismatch", [](Artifact& item) { item.modules.front() += ".other"; });
        reject("shader source or variant mismatch", [](Artifact& item) { item.macros["S15_VARIANT"] = "18"; });
        reject("shader target mismatch", [](Artifact& item) { item.result.targetType = vk; });
        reject("shader target mismatch", [](Artifact& item) { item.layout.target = "spirv"; });
        reject("missing shader entry", [](Artifact& item) { item.result.programs.pop_back(); });
        reject("invalid shader entry", [](Artifact& item) { item.result.programs[1] = item.result.programs[0]; });
    }

    void CheckLiveInputs(IShaderCompilerManager& manager, Path const& work, Path const& fixtures,
        Assemble vulkan, Assemble d3d12, Files const& original)
    {
        auto left = work / "left", right = work / "right";
        auto seed = [&] { WriteFixture(left, names[0], fixtures / "Typed.slang"); };
        seed();
        WriteFixture(right, names[0], fixtures / "Typed.slang");
        auto source = left / names[0];
        auto change = [&] {
            std::ofstream out(source, std::ios::app);
            out.exceptions(std::ios::badbit | std::ios::failbit);
            out << "\n// changed during batch\n";
            out.close();
        };
        auto reason = "spirv " + names[0].generic_string() + ": input changed: dependency changed: " + source.generic_string();
        Request request{left, {vk, dx}, {names[0]}, {}, variant};
        request.cache = work / "cache";
        Compile(manager, request);
        bool edit = false;
        size_t events = 0;
        request.report = [&](Report const& event) {
            Require(event.hit && !event.trace.links && event.trace.targets.empty() &&
                event.module == names[0].generic_string() && event.target == request.targets.at(events),
                "Wrong target or trace on hot lookup");
            if (++events == 2 && edit) change();
        };
        auto hot = Compile(manager, request);
        Require(events == 2, "Missing hot events");
        edit = true;
        events = 0;
        Reject(reason, [&] { Compile(manager, request); });
        Require(events == 2, "Last target callback did not edit the input");
        seed();
        request.report = {};
        request.root = right;
        request.targets = {dx};
        auto other = Compile(manager, request);
        Batch pair{hot.front(), other.front()};
        auto expected = Build(work / "live-expected/assets", pair, vulkan, d3d12);
        for (auto const& [file, bytes] : original)
            Require(expected.at(file) != bytes, "Unchanged live fixture: " + file.string());
        auto output = work / "installed/assets";
        bool assembled = false;
        Reject(reason, [&] {
            Publish({{pair[0], output / vkFile, vulkan}, {pair[1], output / dxFile, [&](auto const& lib, auto const& file) {
                d3d12(lib, file);
                assembled = true;
                change();
            }}});
        });
        Require(assembled && Snapshot(output) == original, "Failed to preserve both live libraries");
        seed();
        auto membershipOutput = work / "membership/assets";
        fs::copy(output.parent_path(), membershipOutput.parent_path(), fs::copy_options::recursive);
        Require(Snapshot(membershipOutput) == original, "Missing membership baseline");
        Require(Build(output, pair, vulkan, d3d12) == expected, "Live retry failed");
        auto extra = Path("Shaders/Additional.slang");
        auto add = [&] {
            Require(!fs::exists(left / extra), "Extra module already exists");
            WriteFixture(left, extra, fixtures / "Typed.slang");
            Require(fs::is_regular_file(left / extra), "Did not add independent module");
        };
        auto membership = "spirv " + fs::canonical(left).generic_string() + ": input changed: module set changed";
        request.root = left;
        request.targets = {vk, dx};
        request.modules.clear();
        events = 0;
        request.report = [&](Report const& event) {
            Require(event.module == names[0].generic_string() && event.target == request.targets.at(events),
                "Unexpected input or target before adding module");
            if (++events == 2) add();
        };
        Reject(membership, [&] { Compile(manager, request); });
        Require(events == 2 && fs::remove(left / extra), "Missing full selection edit");
        events = 0;
        request.modules = {names[0]};
        auto selected = Compile(manager, request);
        Require(events == 2 && selected.size() == 2 && selected[0].modules.size() == 1 &&
            selected[1].modules.size() == 1 && fs::remove(left / extra), "Explicit selection included extra module");
        request.report = {};
        request.modules.clear();
        request.targets = {vk};
        auto complete = Compile(manager, request);
        Require(complete.front().modules.size() == 1, "Expected one original module");
        Batch live{complete.front(), other.front()};
        Require(Build(work / "membership-expected/assets", live, vulkan, d3d12) == expected,
            "Full and selected requests disagree");
        assembled = false;
        Reject(membership, [&] {
            Publish({{live[0], membershipOutput / vkFile, vulkan}, {live[1], membershipOutput / dxFile, [&](auto const& lib, auto const& file) {
                d3d12(lib, file);
                assembled = true;
                add();
            }}});
        });
        Require(assembled && Snapshot(membershipOutput) == original && fs::remove(left / extra), "Published incomplete module set");
        Require(Build(membershipOutput, live, vulkan, d3d12) == expected, "Live module set retry failed");
        std::cout << "Directory additions rejected before return and publication, explicit selection preserved" << std::endl;
        std::cout << "Both hot reports verified, stale batch rejected before return and install, retry matched" << std::endl;
    }

    void CheckRollback(Path const& output, Batch const& b, Assemble vulkan, Assemble d3d12, Files const& expected)
    {
        auto before = Snapshot(output);
        auto manifest = ShaderManifestPath(output / dxFile);
        {
            struct Lock
            {
                HANDLE file;
                ~Lock() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
            } lock{CreateFileW(manifest.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)};
            Require(lock.file != INVALID_HANDLE_VALUE, "Cannot lock " + manifest.string());
            Reject("Cannot install " + manifest.lexically_normal().string(), [&] {
                Build(output, b, vulkan, d3d12);
            });
            Require(Snapshot(output) == before, "Rollback changed the previous output or left candidates");
        }
        Require(Build(output, b, vulkan, d3d12) == expected, "Retry differs from B");
        std::cout << "Rollback preserved " << before.size() << " files, retry matched all four B files" << std::endl;
    }
}

#include "ShaderEntryTests.inc"

int main(int argc, char** argv)
{
    Backend vulkan, d3d12;
    try
    {
        Require(argc == 4, "ShaderBuildProbe <Typed directory> <empty work directory> <vulkan|d3d12|both|entries|layers>");
        std::string_view mode(argv[3]);
        if (mode == "entries" || mode == "layers")
            return CheckEntryTables(argv[1], argv[2], vulkan, d3d12, mode == "entries");
        bool wantVk = mode == "vulkan" || mode == "both", wantDx = mode == "d3d12" || mode == "both";
        Require(wantVk || wantDx, "Unknown mode");
        auto fixtures = fs::canonical(argv[1]) / "Shaders/Test";
        fs::create_directories(argv[2]);
        auto work = fs::canonical(argv[2]);
        Require(fs::is_empty(work), "Expected an empty work directory");
        auto installed = work / "installed/assets";
        auto root = work / "content";
        WriteFixture(root, names[0], fixtures / "Probe.slang");
        WriteFixture(root, names[1], fixtures / "Typed.slang");

        cacore::CAModuleManager modules;
        modules.AddModule("ShaderCompilerSlang");
        modules.LinkModules();
        auto* manager = static_cast<cacore::IModuleManager&>(modules).GetInstance<IShaderCompilerManager>();
        Require(manager != nullptr, "Missing shader compiler manager");
        CheckLoaded(false, false);
        Request request;
        request.root = root;
        request.modules = names;
        request.macros = variant;
        if (wantVk) request.targets.push_back(vk);
        if (wantDx) request.targets.push_back(dx);
        auto a = CheckedCompile(*manager, request, false);
        Batch reversed, isolated, b;
        if (mode == "both")
        {
            std::reverse(request.modules.begin(), request.modules.end());
            reversed = CheckedCompile(*manager, request, false);
            auto other = work / "other";
            WriteFixture(other, names[0], fixtures / "Typed.slang");
            request.modules = {names[0], "Shaders/a/../a/Z.slang"};
            Reject("Duplicate shader module", [&] { Compile(*manager, request); });
            request.modules = {"../other/Shaders/a/Z.slang"};
            Reject("within the content root", [&] { Compile(*manager, request); });
            request.root = other;
            request.modules = {names[0]};
            isolated = CheckedCompile(*manager, request, true);
            fs::rename(other, work / "other-moved");
            request.root = root;
            WriteFixture(root, names[0], fixtures / "Typed.slang");
            b = CheckedCompile(*manager, request, true);
        }
        fs::rename(root, work / "content-moved");
        auto assembleVk = wantVk ? vulkan.Load(vkDll) : nullptr;
        auto assembleDx = wantDx ? d3d12.Load(dxDll) : nullptr;
        CheckLoaded(wantVk, wantDx);
        auto original = Build(installed, a, assembleVk, assembleDx);
        CheckLoaded(wantVk, wantDx);
        if (mode != "both") return 0;
        Require(Build(work / "reversed/assets", reversed, assembleVk, assembleDx) == original,
            "Reversed module selection changed published bytes");
        Build(work / "isolated/assets", isolated, assembleVk, assembleDx);
        auto expected = Build(work / "expected/assets", b, assembleVk, assembleDx);
        for (auto const& [path, bytes] : original)
            Require(expected.at(path) != bytes, "A and B are identical for " + path.string());
        CheckRejections(installed, b, assembleVk, assembleDx, original);
        CheckLiveInputs(*manager, work, fixtures, assembleVk, assembleDx, original);
        Require(Build(installed, a, assembleVk, assembleDx) == original, "Cannot restore offline fixture");
        CheckRollback(installed, b, assembleVk, assembleDx, expected);
        auto partial = work / "partial/assets";
        Build(partial, {a[1]}, nullptr, assembleDx);
        CheckRollback(partial, b, assembleVk, assembleDx, expected);
        return 0;
    }
    catch (std::exception const& error)
    {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
