"""Run one continuous Mesh3D editor session. Only the bootstrap DLL is built here."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
SAMPLE = ROOT / "Samples/Mesh3D"


def edited(source, old, new, count=1):
    if source.count(old) != count:
        raise ValueError(f"Mesh3D fixture changed near {old!r}")
    return source.replace(old, new)


def prepare(workspace, binaries):
    project = workspace / "project"
    content = project / "CAResources"
    game = content / "Game"
    shaders = content / "Shaders"
    saves = workspace / "saves"
    saves.mkdir()
    shutil.copytree(SAMPLE, project, ignore=shutil.ignore_patterns(
        "obj", "bin", "CAAssets", "CAAssets.shader-manifests", ".cascaded", ".vs"))
    entity = dict(id="shader-mesh", name="Mesh", transform=dict(position=[0, 0, 0], rotation=[0, 0, 0],
        scale=[1, 1, 1]), meshRenderer=dict(color=[1, 1, 1], meshPath="Models/Diamond.mesh",
                                        shaderPath="Shaders/SceneColor"))
    (content / "Level.scene").write_text(json.dumps(dict(formatVersion=2,
        scene=dict(name="Shaders", entities=[entity]))), encoding="utf-8")
    manifest = json.loads((project / "ShaderParametersV2.json").read_bytes())
    (saves / "native").write_text(json.dumps(dict(manifest, nativeOutput="Native/SceneColor.g.h")), encoding="utf-8")

    def save(name, source):
        (saves / name).write_text(source, encoding="utf-8")

    # The header already defines the constant at startup. The first edit touches only frag.
    header = shaders / "CameraData.hslang"
    base = header.read_text(encoding="utf-8")
    def define(rgb):
        return base + "\n#define LIVE_TINT float3(" + rgb + ")\n"
    header.write_text(define("1,0,0"), encoding="utf-8")
    save("green", define("0,1,0"))
    save("yellow", define("1,1,0"))
    shader = (shaders / "SceneColor.slang").read_text(encoding="utf-8")
    save("red", edited(shader, "float4(vertex.color, 1)", "float4(vertex.color * LIVE_TINT, 1)"))
    shader = edited(shader, "float4 tint;", "float4 tint;\n    float4 liveColor;")
    shader = edited(shader, "object.tint.rgb;", "object.tint.rgb * object.liveColor.rgb;")
    for channels in ("rgb", "rbg", "grb", "gbr", "brg", "bgr"):
        save(channels, edited(shader, "float4(vertex.color, 1)", f"float4(vertex.color.{channels}, 1)"))
    save("bad-shader", edited(shader, "float4(vertex.color, 1)", "float4(LiveUnknown, 1)"))

    # Observe actual bindings at the draw site. The token belongs to MeshProject's script
    # instance and the key comes from the device queried by that instance on activation.
    entry_path = game / "MeshProject.cs"
    entry = edited(entry_path.read_text(encoding="utf-8"), "public void OnEngineReady() { }", """
    private readonly string token = System.Guid.NewGuid().ToString("N");
    internal static string Identity;
    public void OnEngineReady()
    {
        ulong key = 0;
        // QUERY
        Identity = $"{typeof(MeshProject).Module.ModuleVersionId} {token} {key:x16}";
        EngineLog.Write($"probe=live-ready identity={Identity}");
    }""")
    entry_path.write_text(entry, encoding="utf-8")
    save("query", edited(entry, "// QUERY", """
        var backend = ScriptRenderBackend.Current;
        using var block = backend.CreateShaderStruct("Project::SceneParameters")
            ?? throw new System.InvalidOperationException(backend.GetLastError());
        key = block.LayoutKey;
        Shaders.SceneColor.SceneParameters.ValidateLayout(new ShaderReference("Project", "SceneParameters"), key);
        """))
    render_path = game / "SceneRenderer.cs"
    renderer = edited(render_path.read_text(encoding="utf-8"), "graph.Rast(pass);", """graph.Rast(pass);
                var pose = Convert.ToHexString(MemoryMarshal.AsBytes(camera.Capture().AsSpan()));
                Environment.SetEnvironmentVariable("CASCADED_LIVE_" + frame.Purpose,
                    FormattableString.Invariant($"{draws.Single().Binding.Version} {MeshProject.Identity} {pose} {draws[0].Model.M41:R}"));""")
    render_path.write_text(renderer, encoding="utf-8")
    for name, rgb in (("cyan", "0,1,1"), ("magenta", "1,0,1"), ("scarlet", "1,0,0"),
                      ("blue", "0,0,1"), ("white", "1,1,1"), ("lime", "0,1,0")):
        changed = edited(renderer, "SceneObject.Create(draw.Model, draw.Tint)",
                         "SceneObject.Create(draw.Model, draw.Tint, Vector4.Zero) with "
                         f"{{ LiveColor = new Vector4({rgb},1) }}", count=2)
        save(name, changed)
    with (workspace / "bootstrap.log").open("wb") as log:
        subprocess.run(["dotnet", "build", project / "Scripting/Game/Cascaded.Game.csproj",
                        "--nologo", "--disable-build-servers", "--artifacts-path", workspace / "build",
                        "-o", workspace / "bootstrap", f"-p:GameHostAssembly={binaries / 'Scripting.Managed.dll'}",
                        "-p:NuGetAudit=false"], stdout=log, stderr=subprocess.STDOUT, check=True, timeout=120)
    return project


def verify_diagnostics(workspace):
    """Check the Console's source locations against the exact failing input bytes."""
    evidence = workspace / "project/test_output/shader-frames.tsv"
    statuses = {}
    for row in evidence.read_text(encoding="utf-8").splitlines()[1:]:
        fields = row.split("\t", 17)
        statuses[fields[2]] = fields[-1]
    saves = workspace / "saves"
    slang = (saves / "bad-shader").read_bytes()
    script = (saves / "scarlet").read_bytes() + b"\n#error BrokenLiveScript\n"
    for phase, path, source, token in (("slang-error", "SceneColor.slang", slang, b"LiveUnknown"),
                                       ("script-error", "SceneRenderer.cs", script, b"BrokenLiveScript")):
        line = source[:source.index(token)].count(b"\n") + 1
        if not re.search(rf"{re.escape(path)}(?:\(|:){line}\b", statuses[phase]):
            raise AssertionError(f"{phase} missing {path} line {line} in {evidence}")
    if "manually edited" not in statuses["hand-edit"]:
        raise AssertionError(f"Missing hand-edit diagnostic in {evidence}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--backend", choices=["vulkan", "d3d12"], required=True)
    parser.add_argument("--bin", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo/bin")
    args = parser.parse_args()
    binaries = args.bin.resolve()
    scratch = ROOT / "tmp"
    scratch.mkdir(exist_ok=True)
    workspace = Path(tempfile.mkdtemp(dir=scratch, prefix=f"shader-live-{args.backend}-"))
    print(f"Shader reload evidence in {workspace}", flush=True)
    project = prepare(workspace, binaries)
    # Exercise the default repository topology (workspace tmp under the project).
    csproj = project / "Scripting/Game/Cascaded.Game.csproj"
    csproj.write_text(edited(csproj.read_text(encoding="utf8"), "</Project>", """
      <Target Name="RecordShaderWorkspace" BeforeTargets="CoreCompile">
        <WriteLinesToFile File="../../workspaces.txt" Lines="$(CASCADED_TMP_DIR)|$(GameContentRoot)" />
      </Target>
    </Project>"""), encoding="utf8")
    scene = project / "CAResources/Level.scene"
    original = scene.read_bytes()
    report = workspace / "editor.json"
    env = dict(os.environ, CASCADED_EDITOR_PROJECT_ROOT=str(project), CASCADED_TMP_DIR=str(project / "tmp"),
               CASCADED_EDITOR_ASSET_ROOT=str(project / "CAAssets"),
               CASCADED_GAME_ASSEMBLY=str(workspace / "bootstrap/GameScripts.dll"),
               CASCADED_SHADER_EDITOR_CASE="live", CASCADED_REQUIRE_PROJECT_SHADERS="1",
               CASCADED_EDITOR_FRAME_DIAGNOSTICS="1")
    for name in ("CASCADED_RELOAD_ACCEPTANCE", "CASCADED_GAME_MODULE_EDITOR", "CASCADED_TEST_OFFSCREEN"):
        env.pop(name, None)
    with (workspace / "editor.log").open("wb") as log:
        result = subprocess.run([binaries / "GPUBackendTester.exe", "--backend", args.backend,
            "--test", "TestEditorAgentControl", "--headless", "3", "--report", report],
            cwd=project, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=600)
    if result.returncode or [item["status"] for item in json.loads(report.read_bytes())] != ["pass"]:
        raise RuntimeError(f"{args.backend} shader reload exit={result.returncode}, see {workspace}")
    if scene.read_bytes() != original:
        raise RuntimeError(f"Editor persisted the dirty scene in {workspace}")
    paths = (project / "workspaces.txt").read_text(encoding="utf-8-sig").splitlines()
    if not paths:
        raise RuntimeError("No project shader builds observed")
    for row in paths:
        scratch, staged = (Path(name).resolve() for name in row.split("|"))
        private = staged.parent.parent
        if (scratch != (project / "tmp").resolve() or not scratch.is_dir() or
                private.is_relative_to(project.resolve()) or private.parent.name != "ShaderBuilds" or private.exists()):
            raise RuntimeError(f"Incorrect workspace or cleanup: {row}")
    print(f"Nested temp {scratch}, released {private}", flush=True)
    verify_diagnostics(workspace)
    identity = (project / "test_output/shader-final.txt").read_text(encoding="utf-8").strip()
    print(f"{args.backend} continuous Mesh3D session passed, final {identity}", flush=True)


if __name__ == "__main__":
    main()
