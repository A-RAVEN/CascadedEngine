"""Prove the 15-module v2 library differs from its locked v1 digest only by layout keys."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

root = Path.cwd()
sys.path.insert(0, str(root))
import build

folder = root / "out/build/x64-relWithDebugInfo"
binary = folder / "bin"
work = root / "tmp/thread-review/importer-proof"
work.mkdir(parents=True, exist_ok=True)
sources = json.loads((folder / "compile_commands.json").read_bytes())
v1 = {
    "Vulkan": "0f83c8a6bc1c003d48374a92269275336a0327cb4d84eab91a3e7ea63e0ea26b",
    "D3D12": "82469d12393a73f16f7aaadaca12b44908f9cbc77ba861bb81d8e9a47823b647",
}
header = (root / "Interface/RenderInterface/header/ShaderLibraryArtifact.h").read_text("utf8")
needle = "return legacy ? ReadLegacyStruct(r, value) : cgReadValue(r, value);"
assert header.count(needle) == 1
header = header.replace(needle, """
                if (legacy) return ReadLegacyStruct(r, value);
                if (!cgReadValue(r, value)) return false;
                offsets.push_back(r.offset() - sizeof(value.m_ParameterLayoutKey));
                return true;""")
(work / "probe.cpp").write_text("""
#include <iostream>
#include <vector>
static std::vector<size_t> offsets;
""" + header + """
#include <ShaderLibrary/ShaderLibrary.h>
int main(int argc, char** argv) {
    using namespace graphics_backend;
    std::string digest;
    auto lib = ShaderLibraryArtifact<ShaderLibrary>::Read(argv[1], argv[2], argv[3], digest);
    std::cout << "modules " << lib->m_ShaderFiles.size() << "\\n";
    for (auto pos : offsets) std::cout << "key " << pos << "\\n";
}
""", encoding="utf8")
for target, importer in (("Vulkan", "ShaderImporter_Vulkan.cpp"), ("D3D12", "ShaderImporter_D12.cpp")):
    source = next(s for s in sources if s["file"].endswith("/" + importer))
    options = source["command"].split(" /Fo", 1)[0].split("/nologo", 1)[1].replace("-Zi", "")
    exe = work / (target + ".exe")
    rsp = work / (target + ".rsp")
    rsp.write_text(f'{options} /Fo"{work / "probe.obj"}" /Fe"{exe}" "{work / "probe.cpp"}" '
                   f'/link /LIBPATH:"{folder / "lib"}" CACore.lib fmt.lib mimalloc.dll.lib d3dcompiler.lib '
                   'HashLib.lib ole32.lib user32.lib advapi32.lib', encoding="utf8")
    build.run_msvc(f'cl /nologo @"{rsp}"')
    libraries = []
    for use in ("first", "second"):
        project = work / target / use
        library = project / "assets" / (target + "ShaderLibrary.shLib")
        project.mkdir(exist_ok=True, parents=True)
        subprocess.run([binary / "ShaderLibraryCompiler.exe", binary / f"{target}RenderBackend.dll",
                        root / "CAResources", library.parent], check=True, stdout=subprocess.DEVNULL)
        metadata = project / "assets.shader-manifests" / (library.name + ".manifest")
        libraries.append(library.read_bytes())
        digest = hashlib.sha256(libraries[-1]).hexdigest()
        assert metadata.read_text("ascii").split() == ["shLib-v2", target.lower(), digest]
    data = libraries[0]
    assert data == libraries[1] == (root / "CAAssets" / library.name).read_bytes()
    env = dict(os.environ, PATH=str(binary) + os.pathsep + os.environ["PATH"])
    lines = subprocess.check_output([exe, library, metadata, target.lower()], env=env).decode().splitlines()
    assert "modules 15" in lines, lines[:3]
    offsets = [int(line.split()[1]) for line in lines if line.startswith("key ")]
    assert offsets and offsets == sorted(set(offsets))
    legacy = bytearray(data)
    for pos in reversed(offsets):
        assert 0 <= pos <= len(legacy) - 8
        del legacy[pos:pos+8]
    original = hashlib.sha256(legacy).hexdigest()
    print(target, "v2", len(data), digest, "offsets", offsets)
    print(target, "v1", len(legacy), original, "equal", original == v1[target], flush=True)
    assert original == v1[target]
