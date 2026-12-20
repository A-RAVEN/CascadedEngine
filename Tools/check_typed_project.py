"""Compile v2 consumers and exercise project publication with isolated real shaders."""
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
from unittest.mock import patch
from xml.sax.saxutils import escape

from check_shader_compatibility import COMPATIBLE, replace_once
from check_shader_layouts import CASES, PROBE, ROOT, check
from check_shader_parameters import command
import generate_shader_parameters as generator
from generate_shader_parameters import owned, run


CS = """using Gfx = Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Generated.Graph;
using Tester;

internal static class Consumer
{
    internal static void Bind(Gfx.CRenderBackend device, DrawCallBatch batch,
                              Gfx.GPUTexture texture, Gfx.GPUBuffer buffer)
    {
        using var scene = Typed.Scene.Create(device, "Shared");
        for (int i = 0; i < 3; ++i) scene.Materials[i].Albedo = texture;
        scene.Materials[1].Materials.Gain = 1f;
        scene.Light.Gain = 3f;
        scene.Weights = buffer;
        batch.SetParam("scene", scene);
    }

    internal static void Offline(Compatible.Probe probe, Multi.Scene multi, Mixed.Scene mixed,
                                 Gfx.GPUTexture texture)
    {
        probe.Albedo = texture;
        multi.Tex[2][1] = texture;
        mixed.Mats[2].Tex[1] = texture;
    }
}
"""

CPP = """#include "Library.g.h"
#include <GPUGraph.h>
using namespace graphics_backend;
using namespace Tester;

using Shape = Shapes::Shape;
#define CHECK_SHAPE(Field, ...) static_assert(std::is_same_v<decltype(Shape::Create##Field( \\
    std::declval<CRenderBackend&>(), "Project", 1)), ShaderBuffer<__VA_ARGS__>>)
CHECK_SHAPE(V, ShaderVector<float, 4>);
CHECK_SHAPE(A, ShaderMatrix<float, 2, 2>);
CHECK_SHAPE(B, ShaderMatrix<float, 2, 3>);
CHECK_SHAPE(C, ShaderMatrix<float, 3, 2>);
#undef CHECK_SHAPE

void Bind(CRenderBackend& device, DrawCallBatch& batch,
          castl::shared_ptr<GPUTexture> texture, castl::shared_ptr<GPUBuffer> buffer)
{
    auto scene = Typed::Scene::Create(device, "Shared");
    for (int i = 0; i < 3; ++i) scene.materials[i].albedo = texture;
    scene.materials[1].materials.gain = 1.f;
    scene.light.gain = 3.f;
    scene.weights = buffer;
    batch.SetParam(CANAME("scene"), scene);
}

void Offline(Compatible::Probe& probe, Multi::Scene& multi, Mixed::Scene& mixed,
             castl::shared_ptr<GPUTexture> texture)
{
    probe.albedo = texture;
    multi.tex[2][1] = texture;
    mixed.mats[2].tex[1] = texture;
}
"""


def compile_consumer(source, text, args, negative=True):
    source.write_text(text, encoding="utf8")
    command(args, source.parent)
    print(f"PASS compiled {source.name} against the public SDK")
    if not negative:
        return
    managed = source.suffix == ".cs"
    assignment = "scene.Weights = buffer;" if managed else "scene.weights = buffer;"
    line = text[:text.index(assignment)].count("\n") + 1
    invalid = replace_once(text, assignment, assignment.replace("buffer", "texture"))
    source.write_text(invalid, encoding="utf8")
    try:
        diagnostic = command(args, source.parent, False)
    finally:
        source.write_text(text, encoding="utf8")
    code = "CS0029" if managed else "C(?:2679|2440)"
    location = rf"{re.escape(source.name)}\({line}(?:,\d+)?\)[^\n]*\b{code}\b"
    match = re.search(location, diagnostic)
    check(match and "GPUTexture" in diagnostic and "GPUBuffer" in diagnostic,
          f"wrong diagnostic for assigning texture to weights:\n{diagnostic}")
    print(f"PASS rejected texture assigned to weights at {match.group()}")
    for detail in dict.fromkeys(diagnostic.splitlines()):
        if "GPUTexture" in detail or "GPUBuffer" in detail:
            print(detail)


def check_managed(folder, binary, negative, consumer=CS):
    assembly = escape(str(binary / "Scripting.Managed.dll"))
    (folder / "Consumer.csproj").write_text(f"""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net8.0</TargetFramework>
    <PlatformTarget>x64</PlatformTarget>
    <Nullable>enable</Nullable>
  </PropertyGroup>
  <ItemGroup>
    <Reference Include="Scripting.Managed"><HintPath>{assembly}</HintPath></Reference>
  </ItemGroup>
</Project>
""", encoding="utf8")
    build = ["dotnet", "build", "Consumer.csproj", "--no-incremental", "--nologo", "-v:q"]
    compile_consumer(folder / "Consumer.cs", consumer, build, negative)


def check_native(folder, binary, consumer=CPP, negative=True):
    # Reuse the public dependency include directories, without tester sources,
    # precompiled headers, generated bindings, a project DLL or /clr.
    entries = json.loads((binary.parent / "compile_commands.json").read_bytes())
    entry = next(e for e in entries if Path(e["file"]) == ROOT / "Test/GPUBackendTester/Main.cpp")
    flags = re.findall(r'(?:^|\s)[-/]I("[^"]+"|\S+)', entry["command"])
    includes = []
    for flag in flags:
        path = Path(entry["directory"]) / flag.strip('"')
        if ("header" in path.parts or "_deps" in path.parts
                or (path.parent.name == "codegen" and path.name != "bindings")):
            includes.append("/I" + str(path))
    args = ["cl.exe", "/nologo", "/c", "/std:c++20", "/EHsc", "/Zc:preprocessor", "/utf-8",
            "/bigobj", "/MD", "/DNOMINMAX=1", "/DUSING_EASTL=0", "/DFMT_SHARED",
            *includes, "Consumer.cpp"]
    compile_consumer(folder / "Consumer.cpp", consumer, args, negative)


def snapshot(paths):
    return {p: (p.read_bytes(), p.stat().st_mtime_ns) if p.exists() else None for p in paths}


def declaration_ids(path):
    pattern = r'DeclarationId(?:\[\])?\s*=\s*"([a-fA-F0-9]{64})"'
    return re.findall(pattern, path.read_text(encoding="utf8"))


def check_failures(manifest, binary, managed, native):
    # The manifest has changed, so both files must be replaced on success.
    outputs = [managed, native]
    before = snapshot(outputs)
    invoke = subprocess.run
    targets = []

    def fail_dxil(args, **kwargs):
        targets.append(args[2])
        if args[2] == "dxil":
            raise subprocess.CalledProcessError(42, args)
        return invoke(args, **kwargs)

    with patch.object(subprocess, "run", fail_dxil):
        try:
            run(manifest, binary)
        except ValueError as error:
            check(targets == ["spirv", "dxil"] and "42" in str(error), str(error))
        else:
            raise AssertionError("DXIL failure was ignored")
    check(snapshot(outputs) == before, "target failure changed generated files")

    replace = generator.install

    def fail_native(source, destination, backup):
        if destination == native:
            data = managed.read_bytes()
            check(owned(data.decode("utf8")) and b"Changed" in data
                  and (before[managed] is None or data != before[managed][0]),
                  "second publication fault did not follow a completed first publication")
            raise PermissionError("forced second publication failure")
        return replace(source, destination, backup)

    for fresh in (False, True):
        if fresh:
            managed.unlink()
        before = snapshot(outputs)
        files = set(managed.parent.iterdir()) | set(native.parent.iterdir())
        with patch.object(generator, "install", fail_native):
            try:
                run(manifest, binary)
            except PermissionError as error:
                check("forced second publication failure" in str(error), str(error))
            else:
                raise AssertionError("publication failure was ignored")
        check(snapshot(outputs) == before, "publication failure left partial output")
        check(files == set(managed.parent.iterdir()) | set(native.parent.iterdir()), "staging artifacts left behind")
    print("PASS injected DXIL failure and second publication failure, restored old and removed new files")


def exercise_typed(project, binary):
    root = project / "Content"
    manifest = project / "ShaderParameters.json"
    shader = "Shaders/Test/Typed.slang"
    managed = root / "Game/Library.g.cs"
    native = root / "Native/Library.g.h"
    outputs = [managed, native]
    entries = []
    for module, source in [(shader, PROBE.parent / "Typed" / shader), (COMPATIBLE, PROBE / COMPATIBLE),
                           ("Shaders/Multi.slang", CASES / "multi.slang"),
                           ("Shaders/Mixed.slang", CASES / "mixed.slang")]:
        path = root / module
        path.parent.mkdir(exist_ok=True, parents=True)
        shutil.copyfile(source, path)
        if module == shader:
            # The innermost MaterialsView must not hide its enclosing view
            # in the C# constructor. Both consumers compile the nested access.
            text = path.read_text(encoding="utf8")
            text = replace_once(text, "struct TypedMaterial {", "struct Layer { float gain; };\n"
                                "struct TypedMaterial { Layer materials;")
            path.write_text(text, encoding="utf8")
        entries.append({"module": module, "class": path.stem})
    (root / "Shaders/Shapes.slang").write_text("""
struct ShapeInputs {
    StructuredBuffer<float4> v;
    StructuredBuffer<float2x2> a;
    StructuredBuffer<float2x3> b;
    StructuredBuffer<float3x2> c;
};
ParameterBlock<ShapeInputs> shape;
[shader("fragment")] float4 frag() : SV_Target {
    return shape.v[0] + shape.a[0][1][0] + shape.b[0][1][2] + shape.c[0][2][1];
}
""", encoding="utf8")
    entries.append({"module": "Shaders/Shapes.slang", "class": "Shapes"})
    config = dict(version=2, root="Content", namespace="Tester", output="Game/Library.g.cs", shaders=entries)
    both = dict(config, nativeOutput="Native/Library.g.h")
    tool = [sys.executable, "-B", ROOT / "Tools/generate_shader_parameters.py", manifest, "--bin", binary]
    verify = [*tool, "--check"]

    def save(data):
        manifest.write_text(json.dumps(data), encoding="utf8")

    def reject(expected, args=verify):
        before = snapshot(outputs)
        message = command(args, project, False)
        check(expected in message, f"wrong failure for {expected}:\n{message[-1500:]}")
        check(snapshot(outputs) == before, f"outputs changed after {expected}")
        return message

    save(config)
    reject("conflicting layout", tool)
    # Independently authored samples both declared Root. Keep every array
    # and member intact when combining them into this one positive project.
    for module in ("Multi", "Mixed"):
        path = root / f"Shaders/{module}.slang"
        path.write_text(re.sub(r"\bRoot\b", module + "Root", path.read_text(encoding="utf8")), encoding="utf8")
    reject("missing or stale")
    check(not managed.parent.exists(), "--check created managed directory")
    command(tool, project)
    command(verify, ROOT)
    check(not list(project.rglob("*.h")), "managed-only generation created headers")
    check_managed(managed.parent, binary, negative=False)
    first = snapshot(outputs)
    for invalid in ("../outside.g.h", "Code.h", None):
        save(dict(both, nativeOutput=invalid))
        reject("relative path", tool)
    save(both)
    reject(native.name)
    check(not native.parent.exists(), "--check created native directory")
    command(tool, ROOT)
    original = snapshot(outputs)
    check(original[managed] == first[managed], "enabling native generation changed C#")
    for path in outputs:
        text = path.read_text(encoding="utf8")
        check(owned(text) and str(project) not in text and project.as_posix() not in text, path)
    ids = declaration_ids(managed)
    check(len(set(ids)) == len(ids) == len(entries) and sorted(ids) == sorted(declaration_ids(native)),
          "different or missing declaration IDs")
    save(dict(both, shaders=entries[::-1]))
    command(tool, project)
    command(verify, ROOT)
    check(snapshot(outputs) == original, "module order or cwd changed bytes or timestamps")
    check_managed(managed.parent, binary, negative=True)
    check_native(native.parent, binary)

    managed.unlink()
    reject(managed.name)
    managed.write_bytes(original[managed][0])

    # Make the peer stale too, so publishing before validating both would be observable.
    save(dict(both, namespace="Changed"))
    stale = reject("missing or stale")
    for path in outputs:
        check(path.name in stale, stale)
        path.write_bytes(original[path][0] + b"// hand edit\n")
        reject("refusing to replace")
        reject("refusing to replace", tool)
        path.write_bytes(original[path][0])

    source = (root / shader).read_text(encoding="utf8")
    conflict = replace_once(source, "struct TypedLight { float gain;", "struct TypedLight { float gain; float Gain;")
    (root / shader).write_text(conflict, encoding="utf8")
    reject("conflicting member Gain", tool)
    (root / shader).write_text(source, encoding="utf8")
    save(dict(both, namespace="std"))
    reject("reserved C++ namespace", tool)
    save(dict(both, namespace="Changed"))
    check_failures(manifest, binary, managed, native)
    command(tool, project)
    command(verify, project)
    check(all(path.read_bytes() != original[path][0] for path in outputs), "failed to publish a new generation")
    print("PASS v2 managed-only and dual generation, offline multi/mixed, determinism and output guards")
