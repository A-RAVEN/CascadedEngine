"""Exercise managed modules through real editor play and script reload."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "Test/GameModules/Fixture"

EDITOR_PROBE = """
using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using Fixture.Counter;
using Fixture.Sampler;
using Scripting.Managed;

public sealed class EditorModuleProbe : IGameScript
{
    private const string ContextKey = "game-modules-editor.contexts";
    private bool reportedIdle;

    [ModuleInitializer]
    internal static void ObserveContext()
    {
        var versions = (Dictionary<string, List<WeakReference>>)AppContext.GetData(ContextKey) ?? new();
        if (!versions.TryGetValue(FixtureVersion.Name, out var references))
            versions.Add(FixtureVersion.Name, references = new());
        var context = AssemblyLoadContext.GetLoadContext(typeof(EditorModuleProbe).Assembly);
        references.Add(new WeakReference(context, trackResurrection: true));
        AppContext.SetData(ContextKey, versions);
    }

    public void OnEngineReady() { }
    public void OnStart() { }

    public void OnUpdate(GameUpdateContext update)
    {
        if (update.Play == null)
        {
            if (update.Modules.TryGet<ICounter>(out _) || update.Modules.TryGet<ISampler>(out _))
                Environment.SetEnvironmentVariable("CASCADED_GAME_MODULE_BAD_UPDATE", "idle modules were visible");
            else if (!reportedIdle)
            {
                reportedIdle = true;
                Environment.SetEnvironmentVariable("CASCADED_GAME_MODULE_IDLE", FixtureVersion.Name);
            }
        }
        else if (Environment.GetEnvironmentVariable("CASCADED_GAME_MODULE_FACTORY_FAILURE") != null)
            Environment.SetEnvironmentVariable("CASCADED_GAME_MODULE_BAD_UPDATE", "failed play dispatched an update");

        if (Environment.GetEnvironmentVariable("CASCADED_GAME_MODULE_COLLECT") != "1" &&
            Environment.GetEnvironmentVariable("CA_SCENE_COLLECT") is not ("1" or "zone")) return;
        GC.Collect();
        GC.WaitForPendingFinalizers();
        GC.Collect();
        var versions = (Dictionary<string, List<WeakReference>>)AppContext.GetData(ContextKey);
        string Alive(string version) => versions.TryGetValue(version, out var references)
            ? references.Exists(reference => reference.IsAlive).ToString() : "missing";
        if (Environment.GetEnvironmentVariable("CA_SCENE_COLLECT") is "1" or "zone")
        {
            string scenes = $"{Alive("SceneA")},{Alive("SceneBad")},{Alive("SceneFixed")}";
            Environment.SetEnvironmentVariable("CA_SCENE_CONTEXTS", scenes);
            Environment.SetEnvironmentVariable("CA_ZONE_CONTEXT", Alive("SceneLost"));
            if (scenes == "False,False,True" &&
                (Environment.GetEnvironmentVariable("CA_SCENE_COLLECT") != "zone" || Alive("SceneLost") == "False"))
                Environment.SetEnvironmentVariable("CA_SCENE_COLLECT", null);
            return;
        }
        string contexts = $"{Alive("A")},{Alive("Rejected")},{Alive("B")}";
        if (Environment.GetEnvironmentVariable("CA_COMPONENT_TEST") == "1")
            Environment.SetEnvironmentVariable("CA_COMPONENT_COLLISION_ALIVE", Alive("Collision"));
        Environment.SetEnvironmentVariable("CASCADED_GAME_MODULE_CONTEXTS", contexts);
        if (contexts == "False,False,True" && (Environment.GetEnvironmentVariable("CA_COMPONENT_TEST") != "1" || Alive("Collision") == "False"))
            Environment.SetEnvironmentVariable("CASCADED_GAME_MODULE_COLLECT", null);
    }
}
"""


def verify_trace(trace, scene=False, inspector=False):
    sections = {"initial-idle": []}
    phase = "initial-idle"
    for line in trace.read_text(encoding="utf-8").splitlines():
        if line.startswith("phase "):
            phase = line.removeprefix("phase ")
            if phase in sections:
                raise AssertionError(f"Repeated phase {phase}")
            sections[phase] = []
        else:
            sections[phase].append(line)

    expected = ["initial-idle", "stop", "window-close", "rollback-idle", "rollback-play",
                "throw", "null", "recovery", "publish", "switch", "final-idle"]
    if scene:
        expected.extend(["component-play", "component-rollback", "component-fixed"])
    if inspector:
        expected.extend(["component-preserved", "component-resumed", "body-play"])
    if list(sections) != expected:
        raise AssertionError(f"Unexpected phases: {list(sections)}")
    for phase in ("initial-idle", "rollback-idle", "publish", "final-idle"):
        if sections[phase]:
            raise AssertionError(f"{phase} ran game modules: {sections[phase][:5]}")

    for phase, counter in (("throw", 4), ("null", 5)):
        expected = [f"create A counter={counter}", f"failure A sampler={phase}", f"dispose A counter={counter}"]
        if sections[phase] != expected:
            raise AssertionError(f"{phase} rollback: {sections[phase]}")

    plays = [("stop", "A", 1, 1), ("window-close", "A", 2, 2),
            ("rollback-play", "A", 3, 3), ("recovery", "A", 6, 4), ("switch", "B", 1, 1)]
    if scene:
        plays.extend([("component-play", "SceneA", 1, 1), ("component-rollback", "SceneA", 2, 2),
                      ("component-fixed", "SceneFixed", 1, 1)])
    if inspector:
        plays.extend([("component-preserved", "SceneFixed", 2, 2), ("component-resumed", "SceneFixed", 3, 3),
                      ("body-play", "SceneFixed", 4, 4)])
    for phase, version, counter, sampler in plays:
        lines = sections[phase]
        updates = lines[2:-2]
        create = [f"create {version} counter={counter}", f"create {version} sampler={sampler} counter={counter}"]
        dispose = [f"dispose {version} sampler={sampler}", f"dispose {version} counter={counter}"]
        if lines[:2] != create or lines[-2:] != dispose or not updates or len(updates) % 2:
            raise AssertionError(f"{phase} lifecycle: {lines[:6]} … {lines[-4:]}")
        for offset in range(0, len(updates), 2):
            count = offset // 2 + 1
            expected = [f"event {version} sampler={sampler} count={count}",
                        f"update {version} counter={counter} sampler={sampler} count={count} "
                        f"events={count} shared=True unused=False"]
            if updates[offset:offset + 2] != expected:
                raise AssertionError(f"{phase} update {count}: {updates[offset:offset + 2]}")
        print(f"{phase}: {version} counter {counter}, sampler {sampler}, {len(updates) // 2} updates", flush=True)


def verify_inspector(project, left, right):
    output = project / "test_output"
    default_body = dict(type="fixture.body", version=1, data=dict(Awake=True, Layer=8, Mass=5.5, Mode="Dynamic"))
    default_box = dict(type="fixture.box", version=2, data=dict(Extents=[1, 2, 3], Trigger=True))
    body = dict(default_body, data=dict(Awake=False, Layer=16777217, Mass=7.25, Mode="Fixed"))
    box = dict(default_box, data=dict(Extents=[9.5, 2, 3], Trigger=True))
    for name, additions in (("defaults", [default_body, default_box]), ("edited", [body, box]), ("removed", [body])):
        source = output / (name + ".scene")
        data = json.loads(source.read_bytes())
        if not (data["formatVersion"] == 4 and data["scene"]["name"] == "Editing"):
            raise AssertionError('incorrect inspector scene name or version')
        expected = [dict(left, components=additions + left["components"]),
                    dict(right, components=[default_body, default_box] + right["components"])]
        entities = data["scene"]["entities"]
        if len(entities) != 2:
            raise AssertionError('inspector entity count mismatch')
        for e in expected:
            actual = next(item for item in entities if item["id"] == e["id"])
            if not (actual["components"] == e["components"] and actual["transform"] == e["transform"]):
                raise AssertionError((name, actual))
        print("Inspector", name, [item["type"] for item in additions], left["id"], "other entity unchanged")
    if not (source.read_bytes() == (project / "CAResources/Editing.scene").read_bytes() == (
        project / "CAAssets/Editing.scene").read_bytes()):
        raise AssertionError('editing scene copies differ')
    for shot in ("missing", "restored", "mismatch", "draft", "invalid", "edited", "playing", "removed"):
        if (output / f"component-{shot}.png").stat().st_size <= 100:
            raise AssertionError('invalid component screenshot')
    print("Checked: generated component controls, UUID isolation, play, reload and removal")


def include_ecs(project):
    """Exercise the real sample in the same isolated play and reload sequence."""
    sample = ROOT / "Samples/Ecs"
    content = project / "CAResources"
    shutil.copyfile(sample / "CAResources/Game.cs", content / "EcsGame.cs")
    shutil.copyfile(sample / "CAResources/Movement.scene", content / "Level.scene")
    shutil.copyfile(ROOT / "Test/EcsEditor/PlayProbe.cs", content / "PlayProbe.cs")
    path = project / "Scripting/Game/Cascaded.Game.csproj"
    tree = ET.parse(path)
    group = ET.SubElement(tree.getroot(), "ItemGroup")
    ET.SubElement(group, "ProjectReference", Include=str(sample / "Movement/Movement.csproj"))
    tree.write(path, encoding="utf-8")


def verify_saved_scene(custom, project, component_records):
    actual = json.loads(custom.read_bytes())
    if not (actual["formatVersion"] == 4 and custom.read_bytes() == (project / "CAAssets/Custom.scene").read_bytes()):
        raise AssertionError('custom scene copies or version differ')
    saved = actual["scene"]["entities"][0]
    if not (saved["transform"]["position"] == [2.25,2,3] and saved["components"] == component_records):
        raise AssertionError(f"custom scene transform or components mismatch: {saved}")
    print("Checked: missing package, nested JSON and exact number, v4 save, play and deferred reload")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--backend", choices=["vulkan", "d3d12"], required=True)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "out/build/x64-debug")
    parser.add_argument("--ecs", action="store_true", help="also verify the optional ECS sample")
    parser.add_argument("--components", action="store_true", help="exercise generated scene components and candidate rollback")
    parser.add_argument("--scene-components", action="store_true", help="verify v4 scene reload in the editor")
    parser.add_argument("--component-inspector", action="store_true", help="edit generated components via Inspector")
    args = parser.parse_args()
    if args.component_inspector:
        args.scene_components = True
    if args.scene_components:
        if args.ecs:
            parser.error("the movement and v4 fixtures use different scenes")
        args.components = True
    binaries = args.build_dir.resolve() / "bin"
    scratch = ROOT / "tmp"
    scratch.mkdir(exist_ok=True)
    workspace = Path(tempfile.mkdtemp(prefix=f"game-modules-editor-{args.backend}-", dir=scratch))
    print(f"Editor acceptance artifacts are in {workspace}", flush=True)
    project = workspace / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns("bin", "obj"))
    content = project / "CAResources"
    (content / "EditorModuleProbe.cs").write_text(EDITOR_PROBE, encoding="utf-8")
    (content / "Level.scene").write_text(json.dumps({"formatVersion": 1,
        "scene": {"name": "Game modules", "entities": []}}), encoding="utf-8")
    if args.ecs:
        include_ecs(project)
    if args.components:
        from check_scene_components import add_editor_fixtures
        add_editor_fixtures(project)
    if args.scene_components:
        component_records = [
            {"type": "fixture.box", "version": 2, "data": {"Trigger": True, "Extents": [11,12,13]}},
            {"type": "fixture.zone", "version": 3, "data": {"Layer": 84}},
            {"type": "future.nested", "version": 5, "data": {"list": [False, None, {"id": 10**30}, "abc"]}}]
        entity = {"id": "6cca24a1-2c8b-4da4-a36d-5542538c9c61", "name": "Box", "components": component_records,
                  "transform": {"position": [1,2,3], "scale": [1,1,1], "rotation": [0,0,0]}}
        custom = content / "Custom.scene"
        custom.write_text(json.dumps({"formatVersion": 4, "scene": {"name": "Boxes", "entities": [entity]}}), encoding="utf-8")
        if args.component_inspector:
            left = dict(entity, components=[component_records[1]])
            right = dict(entity, id="bd318ac9-93db-4f23-a322-1fcb7f2b0021",
                         components=[dict(component_records[1], version=99)])
            for name in ("Editing", "Other"):
                data = {"formatVersion": 4, "scene": {"name": name, "entities": [left, right]}}
                (content / (name + ".scene")).write_text(json.dumps(data), encoding="utf-8")
    bootstrap = workspace / "bootstrap"
    with (workspace / "bootstrap.log").open("wb") as log:
        subprocess.run(["dotnet", "build", project / "Scripting/Game/Cascaded.Game.csproj", "--nologo",
            "--disable-build-servers", "--artifacts-path", workspace / "build", "-o", bootstrap,
            f"-p:GameHostAssembly={binaries / 'Scripting.Managed.dll'}", "-p:NuGetAudit=false"],
            stdout=log, stderr=subprocess.STDOUT, check=True, timeout=120)

    trace = workspace / "modules.log"
    report = workspace / "editor.json"
    env = dict(os.environ, CASCADED_EDITOR_PROJECT_ROOT=str(project),
               CASCADED_EDITOR_ASSET_ROOT=str(project / "CAAssets"),
               CASCADED_GAME_ASSEMBLY=str(bootstrap / "GameScripts.dll"),
               CASCADED_GAME_MODULE_EDITOR="1", CASCADED_GAME_MODULE_READINGS=str(trace))
    for key in ("CASCADED_RELOAD_ACCEPTANCE", "CASCADED_SHADER_EDITOR_CASE", "CASCADED_TEST_OFFSCREEN",
                "CASCADED_GAME_MODULE_FACTORY_FAILURE", "CASCADED_GAME_MODULE_THROW_DISPOSE",
                "CASCADED_GAME_MODULE_COLLECT", "CASCADED_GAME_MODULE_CONTEXTS", "CASCADED_GAME_MODULE_IDLE",
                "CASCADED_GAME_MODULE_BAD_UPDATE"):
        env.pop(key, None)
    env["CA_INSPECTOR_TEST"] = "1" if args.component_inspector else "0"
    env["CA_SCENE_TEST"] = "1" if args.scene_components else "0"
    env["CA_COMPONENT_TEST"] = "1" if args.components else "0"
    with (workspace / "editor.log").open("wb") as log:
        result = subprocess.run([binaries / "GPUBackendTester.exe", "--backend", args.backend,
            "--test", "TestEditorAgentControl", "--headless", "3", "--report", report],
            cwd=project, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=360)
    if result.returncode or [item["status"] for item in json.loads(report.read_text(encoding="utf-8"))] != ["pass"]:
        raise SystemExit(f"{args.backend} editor (exit {result.returncode}): {workspace}")
    verify_trace(trace, args.scene_components, args.component_inspector)
    if args.scene_components:
        verify_saved_scene(custom, project, component_records)
    if args.component_inspector:
        verify_inspector(project, left, right)
    if args.components:
        log = (project / "test_output/TestEditorAgentControl.log").read_text("utf-8", errors="replace")
        for marker in ("Components after collision: A,47,11,13,17,91", "Components after repair: B,57,11,13,17,91",
                       "Component contexts: False,False,True collision=False"):
            if marker not in log:
                raise AssertionError(marker)
            print(marker)
    if args.ecs:
        events = trace.with_suffix(".ecs").read_text(encoding="utf-8").splitlines()
        expected = [f"{version} {action}" for version in "AAAAB" for action in ("start", "moved", "disposed")]
        if events != expected:
            raise AssertionError(f"ECS lifecycle: {events}")
        if (content / "Level.scene").read_bytes() != (ROOT / "Samples/Ecs/CAResources/Movement.scene").read_bytes():
            raise AssertionError("Play changed the persisted scene")
        print("Checked: five isolated ECS worlds, initial positions, movement, stale handles and scene file")
    print(f"{args.backend} editor module lifecycle, factory recovery and reload: pass", flush=True)


if __name__ == "__main__":
    main()
