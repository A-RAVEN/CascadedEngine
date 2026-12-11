#include <CACore/CAModuleManager.h>
#include <Compiler.h>
#include <Windows.h>
#include <iostream>

int main(int argc, char** argv)
{
	if (argc != 4) return 1;
	cacore::CAModuleManager modules;
	modules.AddModule("ShaderCompilerSlang");
	modules.LinkModules();
	auto* compiler = static_cast<cacore::IModuleManager&>(modules).GetInstance<ShaderCompilerSlang::IShaderCompilerManager>();
	HMODULE backend = LoadLibraryA(argv[1]);
	using Compile = bool (*)(ShaderCompilerSlang::IShaderCompilerManager*, char const*, char const*);
	auto compile = backend ? reinterpret_cast<Compile>(GetProcAddress(backend, "CompileShaderLibrary")) : nullptr;
	bool success = compiler && compile && compile(compiler, argv[2], argv[3]);
	if (!success) std::cerr << "Shader library build failed for " << argv[2] << " (" << argv[1] << ")\n";
	if (backend) FreeLibrary(backend);
	return success ? 0 : 1;
}
