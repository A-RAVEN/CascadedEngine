#include <CACore/CAModuleManager.h>
#include <ShaderBuild.h>
#include "TargetLayoutJson.h"
#include <Windows.h>
#include <sha256.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace
{
	namespace fs = std::filesystem;
	using namespace ShaderCompilerSlang;

	void PublishJson(fs::path output, std::string const& document)
	{
		if (output.extension() != ".json") throw std::runtime_error("Expected a .json output");
		fs::create_directories(output.parent_path());
		auto temporary = output;
		temporary += ".tmp." + std::to_string(GetCurrentProcessId());
		HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot create temporary layout");
		DWORD written = 0;
		bool ok = document.size() <= MAXDWORD &&
			WriteFile(file, document.data(), static_cast<DWORD>(document.size()), &written, nullptr) &&
			written == document.size();
		if (!CloseHandle(file) || !ok || !MoveFileExW(temporary.c_str(), output.c_str(), MOVEFILE_REPLACE_EXISTING))
		{
			DeleteFileW(temporary.c_str());
			throw std::runtime_error("Cannot publish parameter layout");
		}
	}

	shader_build::Target ParseTarget(std::string_view target)
	{
		if (target == "spirv") return EShaderTargetType::eSpirV;
		if (target == "dxil") return EShaderTargetType::eDXIL;
		throw std::runtime_error("Target must be spirv or dxil");
	}

	fs::path ModulePath(fs::path const& root, fs::path const& input)
	{
		if (input.has_root_path()) throw std::runtime_error("Expected a relative shader path");
		auto file = fs::canonical(root / input);
		auto relative = file.lexically_relative(root);
		if (relative.empty() || *relative.begin() == ".." || file.extension() != ".slang" || !fs::is_regular_file(file))
			throw std::runtime_error("Expected a .slang file within the content root");
		return relative;
	}

	std::string JsonPath(fs::path const& path)
	{
		// Generic Windows file names cannot contain quotes, backslashes or control characters.
		auto value = path.generic_u8string();
		return "\"" + std::string(value.begin(), value.end()) + "\"";
	}

	std::string Projection(shader_build::Module const& module)
	{
		auto const& artifact = module.artifact;
		if (artifact.parameterLayout.empty()) throw std::runtime_error("Missing projection for " + module.name);
		return "{\"version\":1,\"module\":" + JsonPath(module.name) +
			",\"target\":\"" + shader_build::Label(artifact.result.targetType) + "\",\"layout\":" +
			artifact.parameterLayout + ",\"targetLayout\":" + layout_json::Writer{}.Encode(artifact.layout) + "}\n";
	}

	void Reflect(IShaderCompilerManager& manager, char** argv)
	{
		auto target = ParseTarget(argv[2]);
		auto root = fs::canonical(argv[3]);
		shader_build::Request request{root, {target}, {ModulePath(root, argv[4])}};
		request.runtime = false;
		auto results = shader_build::Compile(manager, request);
		PublishJson(fs::absolute(argv[5]), Projection(results.front().modules.front()));
	}

	std::string ArtifactDigest(shader_build::Module const& module)
	{
		auto const& artifact = module.artifact;
		SHA256 hash;
		// Frame each field so entry names, code and JSON have unambiguous boundaries.
		auto append = [&](std::string_view bytes) {
			auto prefix = std::to_string(bytes.size()) + ":";
			hash.add(prefix.data(), prefix.size());
			hash.add(bytes.data(), bytes.size());
		};
		append(module.name);
		append(shader_build::Label(artifact.result.targetType));
		append(layout_json::Writer{}.Encode(artifact.layout));
		append(artifact.parameterLayout);
		for (auto const& program : artifact.result.programs)
		{
			append(std::to_string(static_cast<unsigned>(program.shaderType)));
			append({program.entryPointName.data(), program.entryPointName.size()});
			append({reinterpret_cast<char const*>(program.data.data()), program.data.size()});
		}
		return hash.getHash();
	}

	std::string FileDigest(fs::path const& file)
	{
		std::ifstream input(file, std::ios::binary);
		SHA256 hash;
		char buffer[65536];
		while (input)
		{
			input.read(buffer, sizeof(buffer));
			hash.add(buffer, static_cast<size_t>(input.gcount()));
		}
		if (input.bad() || !input.eof()) throw std::runtime_error("Cannot read " + file.string());
		return hash.getHash();
	}

	struct Backend
	{
		HMODULE handle = nullptr;
		~Backend() { if (handle) FreeLibrary(handle); }

		shader_build::Assemble Load(bool vulkan)
		{
			wchar_t exe[32768];
			auto length = GetModuleFileNameW(nullptr, exe, std::size(exe));
			if (!length || length == std::size(exe)) throw std::runtime_error("Cannot locate executable");
			auto path = fs::path(exe).parent_path() / (vulkan ? "VulkanRenderBackend.dll" : "D3D12RenderBackend.dll");
			handle = LoadLibraryW(path.c_str());
			if (!handle) throw std::runtime_error("Cannot load " + path.string());
			auto get = reinterpret_cast<shader_build::GetAssembler>(GetProcAddress(handle, "GetShaderLibraryAssembler"));
			auto assemble = get ? get() : nullptr;
			if (!assemble) throw std::runtime_error("Missing shader library assembler in " + path.string());
			return assemble;
		}
	};


	std::string Dictionary(std::map<std::string, std::string> const& items)
	{
		std::string result = "{";
		for (auto const& [name, value] : items)
		{
			if (result.size() > 1) result += ',';
			result += layout_json::Writer{}.Quote(name) + ":" + layout_json::Writer{}.Quote(value);
		}
		return result + "}";
	}

	void Report(shader_build::Report const& event)
	{
		size_t entries = 0, layouts = 0;
		for (auto const& item : event.trace.targets)
		{
			entries += item.entryCalls.size();
			layouts += item.layoutCalls;
		}
		std::cout << "\nShaderBuild report {\"module\":" << JsonPath(event.module)
			<< ",\"target\":\"" << shader_build::Label(event.target) << "\",\"hit\":" << (event.hit ? "true" : "false")
			<< ",\"key\":\"" << event.key << "\",\"reason\":" << layout_json::Writer{}.Quote(event.reason)
			<< ",\"toolchain\":" << layout_json::Writer{}.Quote(event.toolchain)
			<< ",\"links\":" << event.trace.links << ",\"layouts\":" << layouts << ",\"entries\":" << entries
			<< ",\"files\":" << Dictionary(event.trace.files) << '}' << std::endl;
	}

	void Host(IShaderCompilerManager& manager, Backend& backend, char** argv)
	{
		std::string name(argv[2]);
		if (name != "Vulkan" && name != "D3D12") throw std::invalid_argument("Unknown host backend");
		bool vk = name == "Vulkan";
		auto target = vk ? EShaderTargetType::eSpirV : EShaderTargetType::eDXIL;
		shader_build::Request request{argv[3], {target}};
		request.cache = argv[5];
		request.report = Report;
		auto result = shader_build::Compile(manager, request);
		auto file = fs::path(argv[4]) / (name + "ShaderLibrary.shLib");
		auto assemble = backend.Load(vk);
		shader_build::Publish({{result.front(), file, assemble}});
	}

	struct Digests
	{
		std::string artifact, projection, assembled;
	};

	std::string AssembleLibrary(Backend& backend, shader_build::Library const& library,
		fs::path const& work, std::vector<Digests>& digests)
	{
		bool vulkan = library.target == EShaderTargetType::eSpirV;
		auto file = work / "CAAssets" / (vulkan ? "VulkanShaderLibrary.shLib" : "D3D12ShaderLibrary.shLib");
		auto assemble = backend.Load(vulkan);
		auto checked = [&](shader_build::Library const& input, fs::path const& candidate) {
			if (&input != &library) throw std::runtime_error("Unexpected library object for assembly");
			for (size_t i = 0; i < input.modules.size(); ++i)
			{
				auto& item = digests.at(i);
				item.assembled = ArtifactDigest(input.modules[i]);
				if (item.assembled != item.artifact)
					throw std::runtime_error("Artifact changed before assembly: " + input.modules[i].name);
			}
			assemble(input, candidate);
		};
		shader_build::Publish({{library, file, checked}});
		return FileDigest(file);
	}

	void Project(IShaderCompilerManager& manager, Backend& backend, int argc, char** argv)
	{
		auto target = ParseTarget(argv[2]);
		fs::path root(argv[3]), work(argv[4]);
		std::string requestId(argv[5]), inputDigest(argv[6]);
		std::string_view mode(argv[7]);
		constexpr char hex[] = "0123456789abcdef";
		if (requestId.size() != 32 || requestId.find_first_not_of(hex) != requestId.npos ||
			inputDigest.size() != 64 || inputDigest.find_first_not_of(hex) != inputDigest.npos)
			throw std::runtime_error("Invalid project request ID or input digest");
		if (mode != "library" && mode != "reflect") throw std::runtime_error("Expected library or reflect");
		if (!root.is_absolute() || !fs::is_directory(root)) throw std::runtime_error("Expected absolute content directory");
		shader_build::Request request{fs::canonical(root), {target}};
		request.runtime = mode == "library";
		request.report = Report;
		for (int i = 8; i < argc; ++i)
		{
			std::string option(argv[i]);
			if (option.starts_with("--cache=")) { request.cache = option.substr(8); continue; }
			if (option.starts_with("--include=")) { request.includes.emplace_back(option.substr(10)); continue; }
			if (option.starts_with("--define="))
			{
				auto split = option.find('=', 9);
				if (split == std::string::npos || split == 9 || split + 1 == option.size())
					throw std::invalid_argument("Expected --define=NAME=VALUE");
				request.macros.emplace(option.substr(9, split - 9), option.substr(split + 1));
				continue;
			}
			auto relative = ModulePath(request.root, argv[i]);
			if (request.parameters.insert(relative.generic_string()).second && !request.runtime)
				request.modules.push_back(relative);
		}
		if (!request.runtime && request.modules.empty()) throw std::runtime_error("Expected modules for reflection");
		fs::create_directories(work);
		work = fs::canonical(work);
		if (!fs::is_empty(work)) throw std::runtime_error("Expected empty project work directory");

		auto const results = shader_build::Compile(manager, request);
		auto const& library = results.at(0);
		std::vector<Digests> digests(library.modules.size());
		for (size_t i = 0; i < library.modules.size(); ++i)
		{
			auto const& module = library.modules[i];
			auto const& item = module.artifact;
			if (item.macros != request.macros || item.result.targetType != target || item.layout.target != shader_build::Label(target) ||
				item.modules.size() != 1 || item.modules.front() != (request.root / module.name).generic_string())
				throw std::runtime_error("Unexpected shader artifact for " + module.name);
			digests[i].artifact = ArtifactDigest(module);
			if (request.parameters.contains(module.name))
			{
				auto json = Projection(module);
				PublishJson(work / (std::to_string(i) + ".json"), json);
				digests[i].projection = SHA256{}(json);
			}
		}
		std::string payload;
		if (request.runtime) payload = AssembleLibrary(backend, library, work, digests);
		std::string index = "{\"version\":1,\"request\":\"" + requestId + "\",\"input\":\"" + inputDigest +
			"\",\"root\":" + JsonPath(library.root) + ",\"target\":\"" + shader_build::Label(target) +
			"\",\"library\":\"" + payload + "\",\"modules\":[";
		for (size_t i = 0; i < library.modules.size(); ++i)
		{
			if (i) index += ',';
			auto const& item = digests[i];
			index += "{\"module\":" + JsonPath(library.modules[i].name) + ",\"target\":\"" + shader_build::Label(target) +
				"\",\"macros\":" + Dictionary(library.macros) + ",\"artifact\":\"" + item.artifact + "\",\"projection\":\"" + item.projection +
				"\",\"assembled\":\"" + item.assembled + "\"}";
		}
		index += "]}\n";
		PublishJson(work / "index.json", index);
		std::cout << "ShaderBuild index " << SHA256{}(index) << std::endl;
	}
}

int main(int argc, char** argv)
{
	bool layout = argc > 1 && std::string_view(argv[1]) == "--reflect";
	bool host = argc > 1 && std::string_view(argv[1]) == "--host";
	bool project = argc > 1 && std::string_view(argv[1]) == "--project";
	if (project ? argc < 8 : argc != ((layout || host) ? 6 : 4))
	{
		std::cerr << "ShaderLibraryCompiler <backend> <content> <output> or "
		             "--reflect <spirv|dxil> <content> <relative.slang> <output.json> or "
		             "--project <spirv|dxil> <absoluteContentRoot> <emptyWorkDir> <requestId> <inputDigest> "
		             "<library|reflect> [relative.slang ...]\n";
		return 1;
	}
	cacore::CAModuleManager modules;
	modules.AddModule("ShaderCompilerSlang");
	modules.LinkModules();
	auto* compiler = static_cast<cacore::IModuleManager&>(modules).GetInstance<ShaderCompilerSlang::IShaderCompilerManager>();
	if (layout || project || host)
	{
		// Keep the DLL loaded through exception handling, including destruction of DLL exceptions.
		Backend assembler;
		try
		{
			if (!compiler) throw std::runtime_error("No shader compiler");
			if (host) Host(*compiler, assembler, argv);
			else if (project) Project(*compiler, assembler, argc, argv);
			else Reflect(*compiler, argv);
			return 0;
		}
		catch (const std::exception& error)
		{
			std::cerr << ((project || host) ? "Project build failed for " : "Reflection failed for ")
				<< argv[(project || host) ? 3 : 4] << " (" << argv[2] << "): " << error.what() << '\n';
			return 1;
		}
	}
	HMODULE backend = LoadLibraryA(argv[1]);
	using Compile = bool (*)(ShaderCompilerSlang::IShaderCompilerManager*, char const*, char const*);
	auto compile = backend ? reinterpret_cast<Compile>(GetProcAddress(backend, "CompileShaderLibrary")) : nullptr;
	bool success = compiler && compile && compile(compiler, argv[2], argv[3]);
	if (!success) std::cerr << "Shader library build failed for " << argv[2] << " (" << argv[1] << ")\n";
	if (backend) FreeLibrary(backend);
	return success ? 0 : 1;
}
