"""Exercise startup shader selection through the editor and check saved scene data."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import tempfile
import sys
from xml.sax.saxutils import escape


ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT / "out/build/x64-debug/bin"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def column_major_game(workspace, content):
    """Build the same Mesh3D game against the two column-major target reflections."""
    project = workspace / "column-major"
    project.mkdir()
    def run(*args):
        with (project / "build.log").open("ab") as log:
            subprocess.run(args, cwd=project, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=90)

    for target in ("spirv", "dxil"):
        run(BIN / "ShaderLibraryCompiler.exe", "--reflect", target, content, "Shaders/SceneColor.slang",
            project / (target + ".json"))
    run(sys.executable, "-B", ROOT / "Tools/CodeGen/shader_parameters.py",
        "--spirv", "spirv.json", "--dxil", "dxil.json", "--namespace", "Cascaded.Samples.Mesh3D.Shaders",
        "--class-name", "SceneColor", "--output", "SceneColor.g.cs")
    # Build both APIs against this variant. Keep generated sources out of the editor's asset root.
    manifest = ROOT / "Samples/Mesh3D/ShaderParametersV2.json"
    shutil.copyfile(manifest, project / manifest.name)
    shutil.copytree(content / "Shaders", project / "CAResources/Shaders")
    run(sys.executable, "-B", ROOT / "Tools/generate_shader_parameters.py", manifest.name, "--bin", BIN)
    # Use the already built public SDK and generator to keep this test isolated.
    fixture = escape((BIN.parent / "render-fixtures/Mesh3D").as_posix())
    root = escape(ROOT.as_posix())
    (project / "Game.csproj").write_text(f"""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup><TargetFramework>net8.0</TargetFramework><AssemblyName>GameScripts</AssemblyName></PropertyGroup>
  <ItemGroup>
    <Compile Include="{root}/Test/Fixtures/MeshRenderGame/*.cs" />
    <Compile Include="{root}/CAResources/Game/*.cs" />
    <Compile Include="{root}/Samples/Mesh3D/CAResources/Game/*.cs"
             Exclude="{root}/Samples/Mesh3D/CAResources/Game/SceneColor.g.cs;{root}/Samples/Mesh3D/CAResources/Game/SceneColorV2.g.cs" />
    <Reference Include="Scripting.Managed"><HintPath>{fixture}/Scripting.Managed.dll</HintPath></Reference>
    <Analyzer Include="{fixture}/Cascaded.AssetGenerator.dll" />
  </ItemGroup>
</Project>
""", encoding="utf-8")
    run("dotnet", "build", "Game.csproj", "-c", "Release", "-p:NuGetAudit=false", "--nologo")
    return project / "bin/Release/net8.0/GameScripts.dll"


def exercise(backend, legacy_dir=None, v2_dir=None):
    (ROOT / "tmp").mkdir(exist_ok=True)
    workspace = Path(tempfile.mkdtemp(prefix=f"shader-editor-{backend}-", dir=ROOT / "tmp"))
    content = workspace / "CAResources"
    shaders = content / "Shaders"
    shaders.mkdir(parents=True)
    products = workspace / "CAAssets"
    filename = ("Vulkan" if backend == "vulkan" else "D3D12") + "ShaderLibrary.shLib"
    library = products / filename
    manifest = workspace / "CAAssets.shader-manifests" / (filename + ".manifest")
    src = ROOT / "Samples/Mesh3D/CAResources/Shaders"
    shutil.copyfile(src / "CameraData.hslang", shaders / "CameraData.hslang")
    scene_shader = (src / "SceneColor.slang").read_text(encoding="utf-8")
    imgui = (ROOT / "IMGUIContext/Resources/Shaders/Imgui.slang").read_text(encoding="utf-8")
    entity = {"id": "shader-mesh", "name": "Mesh", "transform": {"position": [0, 0, 0],
              "rotation": [0, 0, 0], "scale": [1, 1, 1]}, "meshRenderer": {
              "color": [1, 1, 1], "meshPath": "Models/Diamond.mesh", "shaderPath": "Shaders/SceneColor"}}

    def run(case, entities, label=None, game=None):
        label = label or case
        scene = {"formatVersion": 2, "scene": {"name": "Shaders", "entities": entities}}
        (content / "Level.scene").write_text(json.dumps(scene), encoding="utf-8")
        (products / "Level.scene").unlink(missing_ok=True)
        report = workspace / (label + ".json")
        env = dict(os.environ, CASCADED_EDITOR_PROJECT_ROOT=str(workspace), CASCADED_EDITOR_ASSET_ROOT=str(products),
                   CASCADED_SHADER_EDITOR_CASE=case, CASCADED_REQUIRE_PROJECT_SHADERS="1",
                   CASCADED_GAME_ASSEMBLY=str(game or BIN.parent / "render-fixtures/Mesh3D/GameScripts.dll"))
        with (workspace / (label + ".log")).open("wb") as log:
            result = subprocess.run([BIN / "GPUBackendTester.exe", "--backend", backend, "--test",
                "TestEditorAgentControl", "--headless", "3", "--report", report],
                cwd=workspace, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=180)
        # The next tester process clears test_output. Preserve each case's pixel evidence and counters.
        for suffix in (".log", "_editor.txt", "_validation.log"):
            evidence = workspace / "test_output" / ("TestEditorAgentControl" + suffix)
            if evidence.is_file():
                shutil.copyfile(evidence, workspace / (label + "-host" + suffix))
        if result.returncode or [item["status"] for item in json.loads(report.read_text(encoding="utf-8"))] != ["pass"]:
            raise RuntimeError(f"{backend} {label}: exit={result.returncode}, see {workspace}")
        saved = json.loads((products / "Level.scene").read_text(encoding="utf-8-sig"))
        original = [(row["id"], row["meshRenderer"]) for row in entities]
        actual = [(row["id"], row["meshRenderer"]) for row in saved["scene"]["entities"]]
        if actual != original:
            raise RuntimeError(f"Saved scene differs: {workspace}")
        if case == "fallback":
            readings = (workspace / "test_output/TestEditorAgentControl_editor.txt").read_text(encoding="utf-8-sig")
            if not any(line.startswith("project_shader_console=") and digest(library) in line
                       for line in readings.splitlines()):
                raise RuntimeError(f"Console did not identify the mounted fallback: {workspace}")
        print(f"{backend} {label}: exit=0, scene verified ({report})", flush=True)

    def color(rgb):
        return scene_shader.replace("float4(vertex.color, 1)", f"float4(vertex.color * float3({rgb}), 1)")

    run("absent", [entity])
    (shaders / "Imgui.slang").write_text(imgui.replace("return input.Color *", "return 0.0 * input.Color *"), encoding="utf-8")
    broken = shaders / "Broken.slang"
    broken.write_text("not a shader module", encoding="utf-8")
    run("compile-error", [entity])
    broken.unlink()
    target = shaders / "SceneColor.slang"
    target.write_text(color("1,0,0"), encoding="utf-8")
    run("red", [entity])
    previous = digest(library), digest(manifest)
    target.write_text(color("0,1,0"), encoding="utf-8")
    broken.write_text("not a shader module", encoding="utf-8")
    run("fallback", [entity])
    if (digest(library), digest(manifest)) != previous:
        raise RuntimeError(f"Failed import changed previous artifact: {workspace}")
    library.write_bytes(b"corrupt")
    run("corrupt", [entity])
    broken.unlink()
    run("green", [entity])
    if digest(library) == previous[0]:
        raise RuntimeError("Repaired project did not publish the new shader")
    missing = dict(entity, id="missing", meshRenderer=dict(entity["meshRenderer"], shaderPath="Missing::Shaders/SceneColor"))
    run("mixed", [entity, missing])
    # The block variable and resource layout stay fixed. A project can name the type itself.
    target.write_text(color("0,1,0").replace("SceneParameters", "CustomParameters"), encoding="utf-8")
    run("green", [entity], "custom-block")
    # Same field names and total byte count, different matrix interpretation.
    target.write_text(color("0,1,0").replace("float4x4 model", "column_major float4x4 model"), encoding="utf-8")
    run("layout-drift", [entity])
    drift_game = column_major_game(workspace, content) if v2_dir else None
    target.write_text(color("0,1,0"), encoding="utf-8")
    package = workspace / "ExamplePackage"
    dll = BIN / ("VulkanRenderBackend.dll" if backend == "vulkan" else "D3D12RenderBackend.dll")
    with (workspace / "package-build.log").open("wb") as log:
        subprocess.run([BIN / "ShaderLibraryCompiler.exe", dll, content, package], check=True,
                       stdout=log, stderr=subprocess.STDOUT)
    target.write_text(color("1,0,0"), encoding="utf-8")
    external = dict(entity, meshRenderer=dict(entity["meshRenderer"], shaderPath="Example::Shaders/SceneColor"))
    run("third", [external])
    # Same declaration, different module. Do not let the original green
    # SceneColor module or a previous build satisfy this lookup.
    renamed = workspace / "alternate-content"
    (renamed / "Shaders").mkdir(parents=True)
    shutil.copyfile(shaders / "CameraData.hslang", renamed / "Shaders/CameraData.hslang")
    (renamed / "Shaders/Alternate.slang").write_text(color("0,1,0"), encoding="utf-8")
    alternate = workspace / "alternate-package"
    with (workspace / "alternate-build.log").open("wb") as log:
        subprocess.run([BIN / "ShaderLibraryCompiler.exe", dll, renamed, alternate], check=True,
                       stdout=log, stderr=subprocess.STDOUT, timeout=90)
    metadata = workspace / "alternate-package.shader-manifests" / (filename + ".manifest")
    if metadata.read_text(encoding="utf-8").split() != ["shLib-v3", backend, digest(alternate / filename)]:
        raise RuntimeError(f"Invalid alternate package: {workspace}")
    shutil.copyfile(alternate / filename, package / filename)
    shutil.copyfile(metadata, workspace / "ExamplePackage.shader-manifests" / metadata.name)
    other = dict(entity, meshRenderer=dict(entity["meshRenderer"], shaderPath="Example::Shaders/Alternate"))
    run("third", [other], "alternate")
    evidence = (workspace / "alternate-host.log").read_text(encoding="utf-8", errors="replace")
    if not re.search(r"probe=mesh-parameters .*versions=Example::SceneParameters@[1-9]\d* "
                     r"typedUploads=0 typedDraws=0 legacyDraws=1\b", evidence):
        raise RuntimeError(f"Missing alternate module binding evidence: {workspace}")
    for folder, version in ((v2_dir, "shLib-v2"), (legacy_dir, "shLib-v1")):
        if folder is None:
            continue
        legacy = folder / filename
        metadata = folder.with_name(folder.name + ".shader-manifests") / (filename + ".manifest")
        if metadata.read_text(encoding="utf-8").split() != [version, backend, digest(legacy)]:
            raise RuntimeError(f"Expected an original {version} library and matching manifest")
        shutil.copyfile(legacy, package / filename)
        shutil.copyfile(metadata, workspace / "ExamplePackage.shader-manifests" / metadata.name)
        if version == "shLib-v2":
            # Original Mesh3D respects tint. The red project shader would render black here.
            tinted = dict(external, meshRenderer=dict(external["meshRenderer"], color=[0, 1, 0]))
            run("third", [tinted], "v2-layout")
            run("v2-drift", [tinted], game=drift_game)
            if digest(package / filename) != digest(legacy):
                raise RuntimeError("v2 fixture changed during editor validation")
        else:
            run("legacy-layout", [external])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--backend", choices=["vulkan", "d3d12"], required=True)
    parser.add_argument("--bin", type=Path, default=BIN)
    parser.add_argument("--legacy-dir", type=Path, help="Directory containing a pre-v2 Mesh3D shader library")
    parser.add_argument("--v2-dir", type=Path, help="Directory containing an original v2 Mesh3D shader library")
    args = parser.parse_args()
    BIN = args.bin.resolve()
    exercise(args.backend, args.legacy_dir, args.v2_dir)
