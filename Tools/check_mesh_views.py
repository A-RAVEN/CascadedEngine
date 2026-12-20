"""Run the opt-in Mesh3D project with a live editor and independent scene and pixel expectations."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "out/build/x64-relWithDebugInfo"
SAMPLE = ROOT / "Samples/Mesh3D"
WHITE, RED, GREEN, BLUE, MAGENTA, CYAN = "111", "100", "010", "001", "101", "011"


def uuid(i):
    return f"09090909-0404-4404-8404-{i:012d}"


def entity(i, x, color, records=()):
    result = dict(id=uuid(i), name=f"Shape {i}", components=list(records),
                  transform=dict(position=[x, 0, 0], rotation=[0]*3, scale=[1]*3))
    if color:
        result["meshRenderer"] = dict(shaderPath="Shaders/SceneColor", color=list(map(int, color)),
                                      vertices=[-.125, -.125, 0, .125, -.125, 0, 0, .125, 0])
    return result


def scenes(content):
    for name, x, tint, hidden in (("Level", -.375, RED, 4), ("Other", -.25, CYAN, 5), ("Legacy", 0, None, 4)):
        records = [dict(type="mesh.tint", version=1, data=dict(Color=list(map(int, tint))))] if tint else []
        extra = [dict(type="future.nested", version=2, data=dict(A=[1, True, None])),
                 dict(type="mesh.tint", version=3, data=dict(Old=44))]
        entities = [entity(1, x, WHITE, records), entity(2, -.75, GREEN), entity(3, .75, BLUE), entity(hidden, 0, None, extra)]
        if not tint:
            for value in entities:
                del value["components"]
        (content / f"{name}.scene").write_text(json.dumps(dict(formatVersion=4 if tint else 1,
            scene=dict(name=name, entities=entities))), encoding="utf-8")


def instrument(file, pairs):
    source = file.read_text("utf-8")
    for old, new in pairs:
        if source.count(old) != 1:
            raise ValueError((file, old))
        source = source.replace(old, new)
    file.write_text(source, encoding="utf-8")


def prepare(work, binaries):
    project = work / "project"
    shutil.copytree(SAMPLE, project, ignore=shutil.ignore_patterns(
        "obj", "bin", "CAAssets", "CAAssets.shader-manifests", ".cascaded", ".vs"))
    content = project / "CAResources"
    game = content / "Game"
    csproj = project / "Scripting/Game/Cascaded.Game.csproj"
    instrument(csproj, [('>false</MeshEcs>', '>true</MeshEcs>'),
                        ('>$(MSBuildThisFileDirectory)..\\..\\..\\..</EngineRoot>', f'>{ROOT}</EngineRoot>')])
    (content / "ViewVersion.cs").write_text('internal static class ViewVersion { public static readonly string Name = "A"; }\n')
    shutil.copyfile(ROOT / "Test/Fixtures/MeshSceneViews/ViewProbe.cs", content / "ViewProbe.cs")
    instrument(game / "Ecs/MeshViews.cs", [
        ('internal sealed class MeshView :', 'internal sealed partial class MeshView :'),
        ('World.Dispose();', 'var old = System.Linq.Enumerable.ToArray(entities.Values);\n        World.Dispose();'),
        ('removed.Clear();\n        seen.Clear();', 'removed.Clear();\n        seen.Clear();\n        CheckRetired(old);'),
        ('preview.Sync(snapshot, documentGeneration);', 'Trial(snapshot, documentGeneration);\n'
         '    private void Trial(Scene snapshot, int documentGeneration) {\n'
         '        preview.Sync(snapshot, documentGeneration); Probe.Trial(preview);\n    }'),
        ('previewQuery = preview.Read;', '''previewQuery = (s,g) => {
            var result = preview.Read(s,g);
            Environment.SetEnvironmentVariable("CA_VIEW_ROWS", preview.Rows());
            return result;
        };'''),
        ('if (update.Play == null || SceneRuntime.Active is not Scene scene) return;', '''
        if (update.Play == null)
        {
            if (playing != null || update.Modules.TryGet<PlayMeshes>(out _)) throw new Exception("unexpected idle simulation");
            Environment.SetEnvironmentVariable("CA_VIEW_SESSION", "idle");
            return;
        }
        if (SceneRuntime.Active is not Scene scene) throw new Exception("missing scene");'''),
        ('playing.View.Sync(scene, 0);', 'playing.View.Sync(scene, 0);\n        Probe.Play(playing.View, scene);')])
    instrument(game / "MeshProject.cs", [('public void OnStart() { }', 'public void OnStart() { Probe.RemoveCheck(); }')])
    instrument(game / "SceneRenderer.cs", [
        ('if (scene == null && frame.Purpose == ViewportPurpose.Game) return false;',
         'if (scene == null && frame.Purpose == ViewportPurpose.Game) { Environment.SetEnvironmentVariable("CA_VIEW_GAME_IDLE", "1"); return false; }'),
        ('graph.Rast(pass);', '''graph.Rast(pass);
                Environment.SetEnvironmentVariable(frame.Purpose == ViewportPurpose.Game ? "CA_GAME_DRAW" : "CA_VIEW_DRAW",
                    string.Join(";", draws.Select(d => FormattableString.Invariant(
                        $"{d.Id}:{d.Model.M41}:{d.Tint.X},{d.Tint.Y},{d.Tint.Z}:{d.Geometry}"))));''')])
    scenes(content)
    with (work / "bootstrap.log").open("wb") as log:
        subprocess.run(["dotnet", "build", csproj, "--nologo", "--disable-build-servers",
                        "--artifacts-path", work / "build", "-o", work / "bootstrap",
                        f"-p:GameHostAssembly={binaries / 'Scripting.Managed.dll'}", "-p:NuGetAudit=false"],
                       stdout=log, stderr=subprocess.STDOUT, check=True, timeout=120)
    return project


def execute(work, project, binaries, backend, case="views"):
    report = work / "editor.json"
    env = dict(os.environ, CASCADED_EDITOR_PROJECT_ROOT=str(project), CASCADED_EDITOR_ASSET_ROOT=str(project / "CAAssets"),
               CASCADED_GAME_ASSEMBLY=str(work / "bootstrap/GameScripts.dll"), CASCADED_MESH_VIEWS=case,
               CA_VIEW_LOG=str(work / "trace.txt"), CASCADED_REQUIRE_PROJECT_SHADERS="1")
    for key in ("CASCADED_RELOAD_ACCEPTANCE", "CASCADED_GAME_MODULE_EDITOR", "CASCADED_SHADER_EDITOR_CASE",
                "CASCADED_TEST_OFFSCREEN", "CA_VIEW_ROWS", "CA_VIEW_GAME_IDLE", "CA_VIEW_DRAW", "CA_VIEW_SESSION"):
        env.pop(key, None)
    with (work / "editor.log").open("wb") as log:
        result = subprocess.run([binaries / "GPUBackendTester.exe", "--backend", backend,
            "--test", "TestEditorAgentControl", "--headless", "3", "--report", report],
            cwd=project, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=420)
    if result.returncode or [(x["name"], x["status"]) for x in json.loads(report.read_bytes())] != [("TestEditorAgentControl", "pass")]:
        raise RuntimeError(f"{backend} editor (exit {result.returncode}): {work}")
    log = (work / "editor.log").read_text("utf-8", errors="replace")
    if any(x in log for x in ("Validation Error:", "VUID-", "SYNC-HAZARD", "D3D12 ERROR")):
        raise RuntimeError("graphics validation failure")


def equal(value, expected, stage):
    if value != expected:
        raise AssertionError((stage, value, expected))


def pixel(image, x, rgb, label, game=False):
    # Bounding box x = ±0.875. Fit applies 25% horizontal margin. Game uses identity.
    u = round(image.width * (.5 + x / (2 if game else 2*1.25*.875)))
    v = image.height // 2
    expected = tuple(255*int(c) for c in rgb) if rgb else ((0,0,255) if game else (59,65,69))
    for dx in (-1,0,1):
        for dy in (-1,0,1):
            actual = image.getpixel((u+dx,v+dy))[:3]
            if any(abs(a-b)>2 for a,b in zip(actual,expected)):
                raise AssertionError((label, (u+dx,v+dy), actual, expected))

def verify(work, initial):
    output = work / "project/test_output"
    trace = (work / "trace.txt").read_text("utf-8").splitlines()
    for path, data in initial.items():
        equal(path.read_bytes(), data, path)
    expected = {
        "idle": (-.375, RED), "moved": (.375, RED), "magenta": (.375, MAGENTA),
        "removed": (.375, None), "added": (.375, WHITE), "edited": (.375, MAGENTA),
        "play1": (.375, MAGENTA), "stop1": (.375, MAGENTA), "play2": (.375, MAGENTA), "stop2": (.375, MAGENTA),
        "rejected": (.375, MAGENTA), "after-failure": (.25, MAGENTA), "accepted": (.25, MAGENTA),
        "mesh": (.25, MAGENTA), "other": (-.25, CYAN), "legacy": (0, None)}
    events = [line.split("\t") for line in (output / "views.tsv").read_text("utf-8").splitlines()]
    equal([event[0] for event in events], list(expected), "stages")
    retired = {line.split()[1]: int(line.split()[2]) for line in trace if line.startswith("retired ")}
    sessions, previews, generations = [], {}, {}
    trial = {line.split("|")[0][6:]: line[6:].split("|") for line in trace if line.startswith("trial ")}
    for stage, doc, dirty, play, rows, draws, session, game, selection in events:
        x, tint = expected[stage]
        version, token, generation, values = rows.split("|")
        equal(version, "B" if stage in ("accepted","mesh","other","legacy") else "A", stage)
        equal(token, previews.setdefault(version, token), stage)
        equal(doc, {"other":"Other.scene", "legacy":"Legacy.scene"}.get(stage,"Level.scene"), stage)
        equal(generation, generations.setdefault(doc, generation), stage)
        equal(dirty, "0" if stage in ("idle","other","legacy") else "1", stage)
        equal(play, str(int(stage.startswith("play"))), stage)
        hidden = 5 if stage == "other" else 4
        mapped = [f"{uuid(1)}:{x}:0:{','.join(tint) if tint else '-'}", f"{uuid(2)}:-0.75:1:-",
                  f"{uuid(3)}:0.75:2:-", f"{uuid(hidden)}:0:-:-"]
        if stage == "mesh":
            if selection == "-" or selection in [uuid(i) for i in range(1,6)]:
                raise AssertionError("mesh did not create its own entity")
            mapped.append(f"{selection}:0:4:-")
        equal(sorted(values.split(";")), sorted(mapped), stage)
        if stage in ("after-failure", "accepted"):
            key = "Reject" if stage == "after-failure" else "B"
            equal(trial[key][2:], [generation, previous if key == "Reject" else values], key)
        previous = values

        def check(image, items, center, playing):
            label = stage + ("-game" if playing else "")
            targets = [(1,center,tint or WHITE), (2,-.75,GREEN), (3,.75,BLUE)]
            calls = [f"{uuid(i)}:{pos}:{','.join(rgb)}:inline:{uuid(i)}" for i,pos,rgb in targets]
            if stage == "mesh":
                calls.append(f"{selection}:0:1,1,1:mesh:Models/Diamond.mesh")
            equal(sorted(items.split(";")), sorted(calls), label)
            for i,pos,rgb in targets:
                pixel(image, pos, rgb, label, playing)
            if stage not in ("idle","mesh"):
                pixel(image, .375 if playing else -.375, None, label, playing)

        check(Image.open(output / f"view-{stage}.png"), draws, x, False)
        if play == "1":
            if session in sessions or session in previews.values():
                raise AssertionError("shared or reused world")
            sessions.append(session)
            equal(retired[session], 4, "play disposal")
            equal([s.split("|")[-1] for s in trace if s.startswith("start A|" + session + "|")], [values], "play start")
            check(Image.open(output / f"view-{stage}-game.png"), game, 0, True)
        else:
            equal(session, "idle", stage)
    equal(len(set(generations.values())), 3, "distinct documents")
    equal(len(set([*previews.values(), trial["Reject"][1], *sessions])), 5, "independent views")
    equal(trial["B"][1], previews["B"], "published trial")
    for ticket in (previews["A"], trial["Reject"][1]):
        equal(retired[ticket], 4, "retired preview")
    if "ordered B C" not in trace:
        raise AssertionError("no order check after deletion")
    if "removed and switched" not in trace:
        raise AssertionError("no same-generation removal")
    print("PASS Mesh3D: 16 live stages, 2 play images, independent ECS rows, retired sessions, rejected and published trials")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--backend", choices=["vulkan", "d3d12"], required=True)
    parser.add_argument("--build-dir", type=Path, default=BUILD)
    args = parser.parse_args()
    binaries = args.build_dir.resolve() / "bin"
    scratch = ROOT / "tmp"
    scratch.mkdir(exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=f"mesh-views-{args.backend}-", dir=scratch))
    print(f"Mesh3D evidence in {work}", flush=True)
    project = prepare(work, binaries)
    initial = {p: p.read_bytes() for p in (project / "CAResources").glob("*.scene")}
    execute(work, project, binaries, args.backend)
    verify(work, initial)


if __name__ == "__main__":
    main()
