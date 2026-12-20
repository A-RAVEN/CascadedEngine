"""Verify Mesh3D material authoring against real handle queries, graphics, and both files."""
import argparse
import json
from pathlib import Path
import shutil
import tempfile

from PIL import Image
from check_mesh_views import ROOT, BUILD, WHITE, CYAN, MAGENTA, RED, GREEN, entity, equal, execute, instrument, pixel, prepare, uuid


GOLD, LEAF, IVORY = "Models/Gold.mat", "Models/Leaf.mat", "Models/Ivory.mat"
POSITIONS = [-.75, -.25, .25, .75]
STAGES = ["mounted","wrong","no-product","foliage","reopened-leaf","shared","missing","fixed","stale","rebound","version","empty","conflict",
          "magenta","undo","redo","texture","tint","removed","dual-dirty","play","mutated","stopped","retained",
          "reloaded","asset-saved","scene-saved","reopened"]


def record(key):
    return dict(type="mesh.foliage" if key == LEAF else "mesh.standard", version=1, data=dict(Material=key))


def add_materials(content):
    (content / "Models").mkdir(exist_ok=True)
    Image.new("RGBA", (1, 1), (25, 55, 85, 255)).save(content / "Models/Tile.png")
    for name in ("Level", "Conflict", "Version", "Empty"):
        shapes = [entity(i, x, GREEN if i == 4 else WHITE) for i,x in enumerate(POSITIONS,1)]
        if name != "Level":
            for item, keys in zip(shapes, [[GOLD,LEAF], [GOLD], [IVORY], []]):
                item["components"] = [record(k) for k in keys]
        if name == "Version":
            shapes[0]["components"] = [dict(record(GOLD),version=2)]
        if name == "Empty":
            shapes[0] = entity(1, POSITIONS[0], "110", [record(None)])
        (content / f"{name}.scene").write_text(json.dumps(dict(formatVersion=4,
            scene=dict(name=name, entities=shapes))), encoding="utf-8")
    shutil.copyfile(ROOT / "Test/Fixtures/MeshSceneViews/MaterialProbe.cs", content / "MaterialProbe.cs")
    game = content / "Game"
    instrument(game / "Ecs/MeshViews.cs", [
        ("Probe.Play(playing.View, scene);", "playing.View.PlayMaterial(scene);"),
        ("Collect(scene, result);", "Inspect(scene); Collect(scene, result); EndQuery();"),
        ("CheckRetired(old);", "CheckRetired(old); CheckOldHandle();")])
    instrument(game / "Ecs/MeshMaterials.cs", [
        (f"in AssetHandle<{name}Material> handle) =>\n        {{",
         f"in AssetHandle<{name}Material> handle) =>\n        {{\n            Hit(entity, handle, scene, geometry);")
        for name in ("Standard","Foliage")])
    anchor = ':{d.Geometry}"))));'
    instrument(game / "SceneRenderer.cs", [(anchor, anchor + '''
                MeshView.Drawn(frame.Purpose, Environment.GetEnvironmentVariable(
                    frame.Purpose == ViewportPurpose.Game ? "CA_GAME_DRAW" : "CA_VIEW_DRAW"));''')])


def expected(stage, game=False):
    keys = [GOLD,GOLD,IVORY,None]
    colors = [WHITE,WHITE,WHITE,GREEN]
    if stage in ("foliage","reopened-leaf"):
        keys[0], colors[0] = LEAF, CYAN
    if stage in ("missing","stale"):
        keys[2], colors[2] = None, None
    if stage == "empty":
        keys[0], colors[0] = None, "110"
    if stage in ("conflict","version"):
        keys[0], colors[0] = None, None
    if STAGES.index(stage) >= STAGES.index("magenta") and stage != "undo":
        colors[0] = colors[1] = MAGENTA
    if stage == "tint" or STAGES.index(stage) >= STAGES.index("dual-dirty"):
        colors[0] = RED
    if game and stage == "mutated":
        colors[0], colors[1] = GREEN, CYAN
    return keys, colors


def check_draw(stage, hits, draws, image=None, game=False):
    keys, colors = expected(stage, game)
    label = stage + ("-game" if game else "")
    equal(sorted(hits.split("|")[1].split(";")), sorted(
        f"{uuid(i)}:{'Foliage' if k == LEAF else 'Standard'}Material:{k}"
        for i,k in enumerate(keys,1) if k), label)
    equal(sorted(draws.split(";")), sorted(f"{uuid(i)}:{x}:{','.join(rgb)}:inline:{uuid(i)}"
          for i,(x,rgb) in enumerate(zip(POSITIONS,colors),1) if rgb), label)
    if image is not None:
        for x,rgb in zip(POSITIONS,colors):
            pixel(image,x,rgb,label,game)


def check_disk(output, stage):
    folder = output / "disk" / stage
    for root in (folder / "src", folder / "dst"):
        for name in (GOLD,IVORY,LEAF):
            file = root / Path(name).name
            if stage == "no-product" and name == LEAF and root.name == "dst" or (
                    stage == "missing" and name == IVORY and root.name == "src"):
                equal(file.exists(),False,file)
                continue
            saved = name == GOLD and stage in ("asset-saved","scene-saved","reopened")
            info = dict(type="material.standard", version=1, data=dict(Albedo=[1,0 if saved else 1,1,1],
                        Metallic=.5 if saved else 0, Roughness=.5, AlbedoMap="Models/Tile.png" if saved else None))
            if name == LEAF:
                info = dict(type="material.foliage", version=1, data=dict(Albedo=[0,1,1,1], WindStrength=0))
            equal(json.loads(file.read_bytes()),info,file)
        data = json.loads((root / "Level.scene").read_bytes())
        equal(data["formatVersion"], 4,stage)
        left = LEAF if stage == "reopened-leaf" else GOLD
        records = [[record(left)], [record(GOLD)], [record(IVORY)], []]
        if stage in ("scene-saved","reopened"):
            records[0].append(dict(type="mesh.tint",version=1,data=dict(Color=[1,1,0])))
        rows = data["scene"]["entities"]
        equal([r["id"] for r in rows],[uuid(i) for i in range(1,5)],stage)
        equal([r["components"] for r in rows],records,stage)
        equal([r["transform"]["position"][0] for r in rows],POSITIONS,stage)
    for file in ("Level.scene", "Gold.mat"):
        equal((folder / "src" / file).read_bytes(),(folder / "dst" / file).read_bytes(),stage)


def verify(work):
    output = work / "project/test_output"
    events = [line.split("\t") for line in (output / "views.tsv").read_text("utf-8").splitlines()]
    extra = [line.split("\t") for line in (output / "materials.tsv").read_text("utf-8").splitlines()]
    for rows in (events,extra):
        equal([r[0] for r in rows], STAGES, "material stages")
    trace = (work / "trace.txt").read_text("utf-8").splitlines()
    sessions = {}
    for (stage, doc, dirty, play, mapping, draws, session, game, selected), (_,hits,gamehits,asset,unsaved,undo,redo,error,rejected) in zip(events,extra):
        playing = stage in ("play","mutated")
        equal(play, str(int(playing)), stage)
        equal(doc, stage.title()+".scene" if stage in ("conflict","version","empty") else "Level.scene", stage)
        version, token, generation, values = mapping.split("|")
        equal(version, "B" if STAGES.index(stage) >= STAGES.index("reloaded") else "A", stage)
        equal(token,sessions.setdefault(version,token),stage)
        equal(hits.split("|")[0],token,stage)
        check_draw(stage,hits,draws,Image.open(output / f"view-{stage}.png"))
        if playing:
            equal(session,sessions.setdefault("play",session), stage)
            equal(gamehits.split("|")[0],session,stage)
            check_draw(stage,gamehits,game,Image.open(output / f"view-{stage}-game.png"),True)
        diagnoses = {"missing":[uuid(3),IVORY,"缺失"], "stale":[uuid(3),IVORY,"登记已失效"],
                     "conflict":[uuid(1),GOLD,LEAF,"冲突"], "version":[uuid(1),GOLD,"版本不符"]}
        if stage in diagnoses:
            for expected_part in diagnoses[stage]:
                if expected_part not in error:
                    raise AssertionError((stage,error))
        else:
            equal(error, "-", stage)
        changed = stage == "foliage" or STAGES.index("tint") <= STAGES.index(stage) <= STAGES.index("asset-saved")
        equal(dirty,str(int(changed)),stage)
        if stage in ("magenta","undo","redo","texture","retained","reloaded","asset-saved","reopened"):
            equal(asset,GOLD,stage)
            equal(unsaved,"0" if stage in ("undo","asset-saved","reopened") else "1",stage)
            equal((undo,redo), {"magenta":("1","0"),"undo":("0","1"),"redo":("1","0"),
                                "reopened":("0","0")}.get(stage,("3","0")),stage)
        check_disk(output, stage)
    equal(len({e[4].split("|")[2] for e in events if e[0] in ("fixed","stale","rebound")}),1,"same document")
    first_stale = next(line.split("\t") for line in trace if line.startswith("stale\t"))
    check_draw("stale", first_stale[1],first_stale[2])
    if "repaired " + sessions["A"] not in trace:
        raise AssertionError("no fresh Ivory handle")
    equal(len(set(sessions.values())),3,"scope isolation")
    for key in ("A","play"):
        if "expired " + sessions[key] not in trace:
            raise AssertionError("old handle alive: " + key)
    frames = [line.split("\t") for line in trace if line.startswith("frame\t")]
    for revision,stage in enumerate(("magenta","undo","redo","texture","texture"),1):
        first = next(frame for frame in frames if frame[2]=="Preview" and int(frame[3]) == revision)
        check_draw(stage,first[4],first[5])
    first = next(frame for frame in frames if frame[2] == "Game")
    check_draw("play",first[4],first[5],game=True)
    print("PASS Mesh3D materials: 28 stages, 30 PNGs, first draws, typed queries, source/product, scope isolation")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--backend", choices=["vulkan", "d3d12"], required=True)
    parser.add_argument("--build-dir", type=Path, default=BUILD)
    args = parser.parse_args()
    (ROOT / "tmp").mkdir(exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=f"mesh-materials-{args.backend}-", dir=ROOT / "tmp"))
    print(f"Mesh3D evidence in {work}",flush=True)
    binaries = args.build_dir.resolve() / "bin"
    project = prepare(work,binaries,add_materials)
    originals = {project / "CAResources" / name: (project / "CAResources" / name).read_bytes()
                 for name in ("Empty.scene","Version.scene","Conflict.scene")}
    execute(work,project,binaries,args.backend,"materials")
    for path,raw in originals.items():
        equal(path.read_bytes(),raw,path)
    verify(work)


if __name__ == "__main__":
    main()
