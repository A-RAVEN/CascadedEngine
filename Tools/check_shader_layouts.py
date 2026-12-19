"""Exercise linked shader reflection, layout diagnostics and the legacy library command."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SCENE = ROOT / "Samples/Mesh3D/CAResources"
PROBE = ROOT / "Test/ShaderParameters/Content"
MODULE = "Shaders/SceneColor.slang"


def check(condition, detail):
    if not condition:
        raise ValueError(detail)


def invoke(binary, *args, success=True):
    proc = subprocess.run([binary, *args], cwd=binary.parent, capture_output=True, timeout=45)
    text = (proc.stdout + proc.stderr).decode("utf8", "replace")
    check((proc.returncode == 0) == success, f"{args} exit={proc.returncode}\n{text[-1800:]}")
    return text


def fields(items):
    result = {v["name"]: v for v in items}
    check(len(items) == len(result), "duplicate fields")
    return result


def reflect(binary, target, root, shader, path):
    args = ("--reflect", target, root, shader, path)
    invoke(binary, *args)
    raw = path.read_bytes()
    invoke(binary, *args)
    check(raw == path.read_bytes(), "non-deterministic layout")
    check(ROOT.as_posix().encode() not in raw, "workspace path in layout")
    doc = json.loads(raw)
    check((doc["version"], doc["target"], doc["module"]) == (1, target, shader), doc)
    return doc["layout"]


def block(layout, name):
    node = fields(layout["parameters"])[name]["type"]
    check(node["kind"] == "parameterBlock" and node["element"]["kind"] == "struct", node)
    return fields(node["element"]["fields"])


def check_scene(layout, target):
    check(set(fields(layout["entries"])) == {"vert", "frag"}, "wrong stages")
    params = block(layout, "sceneParams")
    check(set(params) == {"camera", "objectData"}, params)
    for index, (key, type_name, size, matrix) in enumerate((
        ("camera", "CameraData", 64, "viewProjMatrix"), ("objectData", "SceneObject", 80, "model")
    )):
        item = params[key]
        value = item["type"]
        category = "shaderResource" if target == "dxil" else "descriptorTableSlot"
        check(item.get("bindings") == [dict(category=category, slot=index, space=0, count=1)], item)
        check(value["access"] == "read", value)
        check(value["resource"] == "structuredBuffer" and value["elementStride"] == size, value)
        element = value["element"]
        check(element["name"] == type_name and element["size"] == size, element)
        members = fields(element["fields"])
        m = members[matrix]["type"]
        check(members[matrix]["offset"] == 0 and (m["rows"], m["columns"], m["major"]) == (4, 4, "row"), m)
        if index:
            check(members["tint"]["offset"] == 64 and members["tint"]["type"]["size"] == 16, members)


def check_probe(layout, target):
    params = block(layout, "probe")
    image = params["albedo"]["type"]
    check(image["resource"] == "texture" and image["dimension"] == "2d", image)
    check(params["linearSampler"]["type"]["kind"] == "sampler", params)
    element = params["objects"]["type"]["element"]
    members = fields(element["fields"])
    samples = members["samples"]["type"]
    axes = members["axes"]["type"]
    pair = fields(members["pair"]["type"]["fields"])
    check(pair["weight"]["offset"] == 8 and pair["uv"]["offset"] == 0, pair)
    check(members["samples"]["offset"] == 80 and samples["length"] == 3 and samples["elementStride"] == 8, samples)
    check((axes["rows"], axes["columns"], axes["major"]) == (2, 3, "row"), axes)
    check((params["objects"]["type"]["elementStride"], members["axes"]["offset"], members["pair"]["offset"])
          == ((160, 112, 144) if target == "spirv" else (140, 104, 128)), element)
    print("Probe stride", params["objects"]["type"]["elementStride"], "axes", members["axes"]["offset"],
          "pair", members["pair"]["offset"])


def check_boundary(layout, target):
    # Slang can warn when it moves opaque fields out of a constant buffer.
    # A successful compile still has a distinct layout for each use of Child.
    check([entry["name"] for entry in layout["entries"]] == ["frag"], layout["entries"])
    members = block(layout, "scene")
    check(set(members) == {"lead", "value", "cb", "nested", "end"}, members)
    check((members["lead"]["offset"], members["value"]["offset"], members["end"]["offset"])
          == (0, 16, 32 if target == "spirv" else 20), members)
    for name, kind in (("value", "struct"), ("cb", "constantBuffer"), ("nested", "parameterBlock")):
        item = members[name]["type"]
        check(item["kind"] == kind, item)
        if kind != "struct":
            check(item["elementOffset"] == 0, item)
            item = item["element"]
        check(item["kind"] == "struct" and item["name"] == "Child", item)
        child = fields(item["fields"])
        check(child["scale"]["offset"] == 0 and child["samp"]["type"]["kind"] == "sampler", child)
        tex = child["tex"]["type"]
        check(tex["resource"] == "texture" and tex["dimension"] == "2d", tex)


def run(bin_dir):
    binary = bin_dir.resolve() / "ShaderLibraryCompiler.exe"
    with tempfile.TemporaryDirectory(prefix="shader layout ") as work:
        base = Path(work)
        path = base / "generated/layout.json"
        for target, backend in (("spirv", "Vulkan"), ("dxil", "D3D12")):
            check_scene(reflect(binary, target, SCENE, MODULE, path), target)
            boundary = base / "generated" / f"boundary.{target}.json"
            check_boundary(reflect(binary, target, PROBE, "Shaders/Boundary.slang", boundary), target)
            check_probe(reflect(binary, target, PROBE, "Shaders/LayoutProbe.slang", path), target)
            before = path.read_bytes()
            invalid = base / "broken.slang"
            invalid.write_text("broken shader {", encoding="utf8")
            for mode, root, name in ((target, base, invalid.name), (target, base, "missing.slang"),
                                     ("invalid", SCENE, MODULE), (target, base, str(invalid)),
                                     (target, path.parent, "../broken.slang")):
                msg = invoke(binary, "--reflect", mode, root, name, path, success=False)
                check(name in msg and before == path.read_bytes(), "missing diagnostic or stale output overwritten")
            invoke(binary, "--reflect", target, SCENE, MODULE, invalid, success=False)
            check(invalid.read_text("utf8") == "broken shader {", "source overwritten")
            invalid.write_text("struct Empty { float4 value; };", encoding="utf8")
            invoke(binary, "--reflect", target, base, invalid.name, path, success=False)
            check(path.read_bytes() == before, "entry-less layout replaced valid output")
            check(not list(path.parent.glob("*.tmp.*")), "temporary output leaked")
            output = base / backend
            invoke(binary, binary.parent / (backend + "RenderBackend.dll"), SCENE, output)
            library = backend + "ShaderLibrary.shLib"
            check((output / library).stat().st_size > 0, "no library")
            check((base / (backend + ".shader-manifests") / (library + ".manifest")).stat().st_size > 0,
                  "no library manifest")
            print(target, "layout, deterministic output, failures and legacy build passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo/bin")
    run(parser.parse_args().bin)
