#include <CACore/CAModuleManager.h>
#include <Compiler.h>
#include <Windows.h>
#include <filesystem>
#include <iostream>
#include <string_view>

namespace
{
	namespace fs = std::filesystem;
	using namespace ShaderCompilerSlang;

	void Publish(fs::path output, std::string const& document)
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

	void Reflect(IShaderCompilerManager& manager, char** argv)
	{
		const std::string target(argv[2]);
		if (target != "spirv" && target != "dxil") throw std::runtime_error("Target must be spirv or dxil");
		auto root = fs::canonical(argv[3]);
		fs::path input(argv[4]);
		if (input.has_root_path()) throw std::runtime_error("Expected a relative shader path");
		auto file = fs::canonical(root / input);
		auto relative = file.lexically_relative(root);
		if (relative.empty() || *relative.begin() == ".." || file.extension() != ".slang" || !fs::is_regular_file(file))
			throw std::runtime_error("Expected a .slang file within the content root");
		auto module = relative.generic_u8string();
		// Generic Windows file names cannot contain quotes, backslashes or control characters.
		std::string id(module.begin(), module.end());
		using Export = bool (*)(IShaderCompiler*, void*, void (*)(void*, const char*));
		auto reflect = reinterpret_cast<Export>(GetProcAddress(GetModuleHandleW(L"ShaderCompilerSlang.dll"),
			"ExportParameterLayout"));
		if (!reflect) throw std::runtime_error("No ExportParameterLayout in ShaderCompilerSlang");
		auto compiler = manager.AquireShaderCompilerShared();
		compiler->BeginCompileTask();
		struct End { IShaderCompiler* compiler; ~End() { compiler->EndCompileTask(); } } end{compiler.get()};
		compiler->AddInlcudePath(root.generic_string().c_str());
		compiler->AddSourceFile(file.generic_string().c_str());
		compiler->EnableDebugInfo();
		compiler->SetTarget(target == "spirv" ? EShaderTargetType::eSpirV : EShaderTargetType::eDXIL);
		std::string json;
		bool ok = reflect(compiler.get(), &json, [](void* dst, const char* data) noexcept {
			try { *static_cast<std::string*>(dst) = data; }
			catch (...) { static_cast<std::string*>(dst)->clear(); }
		});
		if (!ok || json.empty()) throw std::runtime_error(json.empty() ? "Missing reflection result" : json);
		Publish(fs::absolute(argv[5]), "{\"version\":1,\"module\":\"" + id +
			"\",\"target\":\"" + target + "\",\"layout\":" + json + "}\n");
	}
}

int main(int argc, char** argv)
{
	bool layout = argc > 1 && std::string_view(argv[1]) == "--reflect";
	if (argc != (layout ? 6 : 4))
	{
		std::cerr << "ShaderLibraryCompiler <backend> <content> <output> or "
		             "--reflect <spirv|dxil> <content> <relative.slang> <output.json>\n";
		return 1;
	}
	cacore::CAModuleManager modules;
	modules.AddModule("ShaderCompilerSlang");
	modules.LinkModules();
	auto* compiler = static_cast<cacore::IModuleManager&>(modules).GetInstance<ShaderCompilerSlang::IShaderCompilerManager>();
	if (layout)
	{
		try
		{
			if (!compiler) throw std::runtime_error("No shader compiler");
			Reflect(*compiler, argv);
			return 0;
		}
		catch (const std::exception& error)
		{
			std::cerr << "Reflection failed for " << argv[4] << " (" << argv[2] << "): " << error.what() << '\n';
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
