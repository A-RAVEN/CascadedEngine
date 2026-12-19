"""Exercise linked shader reflection, layout diagnostics and the legacy library command."""
import argparse
from pathlib import Path
import shutil
import tempfile

from shader_target_layouts import (DEFAULT_BIN, ROOT, SCENE, TARGETS, artifact, check, check_scene_nodes,
                                   decode_library, invoke, reflect_document)

PROBE = ROOT / "Test/ShaderParameters/Content"
MODULE = "Shaders/SceneColor.slang"
CASES = PROBE.parent / "Cases"


def fields(items):
    result = {v["name"]: v for v in items}
    check(len(items) == len(result), "duplicate fields")
    return result


def reflect(binary, target, root, shader, path):
    return reflect_document(binary, target, root, shader, path)["layout"]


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


# Slang 2026.24.2 binding types and linked layouts, independently captured
# with the SDK probe. All slots below are relative to their owning node.
SAMPLER, TEXTURE, CB, PB, RAW = 1, 2, 3, 4, 6


def offset(node, category="byte", group="offsets"):
    matches = [item for item in node[group] if item["category"] == category]
    check(len(matches) == 1, f"{node.get('path')} {category}: {node[group]}")
    return matches[0]


def index(node, category="byte", group="offsets"):
    item = offset(node, category, group)
    if category in ("binding", "t", "s", "b"):
        check(item["space"] == 0, item)
    return item["index"]


def descriptors(node, vk, expected):
    # The tuples are type, count and DXIL register. Each SPIR-V range here
    # occupies one binding even when there are multiple array elements.
    categories = {SAMPLER: "s", TEXTURE: "t", CB: "b", RAW: "t"}
    wanted = [dict(set=0, index=i, space=0, type=kind, count=count,
                   category="binding" if vk else categories[kind], slot=i if vk else slot)
              for i, (kind, count, slot) in enumerate(expected)]
    check(node["descriptors"] == wanted, f"{node['path']}: {node['descriptors']} expected {wanted}")


def simple_ranges(node, vk, expected):
    descriptors(node, vk, expected)
    wanted = [dict(type=kind, count=count, set=0, first=i, descriptors=1)
              for i, (kind, count, _) in enumerate(expected)]
    check(node["ranges"] == wanted, f"{node['path']}: {node['ranges']} expected {wanted}")


def check_data(nodes, vk):
    simple_ranges(nodes["scene->"], vk, [(RAW, 1, 0), (CB, 1, 0)])
    check(nodes["scene->.items"]["elementStride"] == (416 if vk else 200), "Tree buffer stride")
    for path in ("scene->.items[record]", "scene->.constants->"):
        tree = nodes[path]
        array = nodes[path + ".nodes"]
        leaves = nodes[path + ".nodes[].leaves"]
        b = nodes[path + ".nodes[].leaves[].b"]
        matrix = nodes[path + ".nodes[].basis"]
        if vk:
            expected = (416, 416, 16, 128, 32, 336, 80, 16)
            offsets = (16, 16, 16)
        elif path.endswith("[record]"):
            expected = (200, 200, 4, 64, 16, 156, 36, 12)
            offsets = (4, 4, 4)
        else:
            expected = (260, 272, 16, 80, 16, 212, 48, 16)
            offsets = (16, 16, 4)
        check(tree["typeName"] == "Tree" and (array["length"], leaves["length"]) == (3, 2), path)
        check((b["scalar"], b["columns"]) == ("float32", 3), b)
        check((matrix["rows"], matrix["columns"], matrix["major"]) == (2, 3, "row"), matrix)
        for item in (array, leaves):
            check(item["elementStride"] == offset(item)["stride"], item)
        check((index(array), index(leaves), index(b)) == offsets, f"{path}: unexpected field offset")
        address = index(array) + 2 * array["elementStride"] + index(leaves) + leaves["elementStride"] + index(b)
        actual = (tree["size"], tree["stride"], tree["alignment"], array["elementStride"],
                  leaves["elementStride"], address, index(matrix), matrix["matrixStride"])
        check(actual == expected, f"{path}: {actual} expected {expected}")


def check_boundary_nodes(nodes, vk):
    scene, root = nodes["scene"], nodes["scene->"]
    value, cb, nested = (nodes["scene->." + name] for name in ("value", "cb", "nested"))
    check((value["fieldRange"], cb["fieldRange"], nested["fieldRange"]) == (0, 2, 3), root)
    check((value["kind"], cb["kind"], nested["kind"]) == ("struct", "constantBuffer", "parameterBlock"), root)
    check((index(value), index(nodes["scene->.cb->"]), index(nodes["scene->.nested->"])) == (16, 0, 0), root)
    for path in ("scene->.value", "scene->.cb->", "scene->.nested->"):
        check(nodes[path]["typeName"] == "Child" and index(nodes[path + ".scale"]) == 0, path)
        simple_ranges(nodes[path], vk, [(TEXTURE, 1, 0), (SAMPLER, 1, 0)])
    descriptors(root, vk, [(TEXTURE, 1, 0), (SAMPLER, 1, 0), (CB, 1, 0), (TEXTURE, 1, 1), (SAMPLER, 1, 1)])
    descriptors(cb, vk, [(CB, 1, 0), (TEXTURE, 1, 0), (SAMPLER, 1, 0)])
    check(root["ranges"] == [
        dict(type=TEXTURE, count=1, set=0, first=0, descriptors=1),
        dict(type=SAMPLER, count=1, set=0, first=1, descriptors=1),
        dict(type=CB, count=1, set=0, first=2, descriptors=3),
        dict(type=PB, count=1, set=None, first=None, descriptors=0),
    ], root["ranges"])
    check(cb["ranges"] == [dict(type=CB, count=1, set=0, first=0, descriptors=3)], cb)
    check([(child["range"], child["space"]) for child in root["subobjects"]] == [(2, 0), (3, 0)], root)
    cb_child, pb_child = root["subobjects"]
    b, t, s = ("binding",) * 3 if vk else ("b", "t", "s")
    check(index(pb_child, "subspace") == index(nested, "subspace") == 0, pb_child)
    check(all(index(cb_child, cat) == index(cb, cat) for cat in (b, t, s)), cb_child)
    # Follow container, element and field origins independently for each category.
    outer = index(scene, "subspace")
    inner = outer + index(root, "subspace") + index(nested, "subspace")
    for path, space, start, origins, expected in (
        ("scene->.value", outer, index(scene, b, "container"), [root, value], (0, 0, 1, 2) if vk else (0, 0, 0, 0)),
        ("scene->.cb->", outer, index(root, b) + index(cb, b) + index(cb, b, "container"),
         [root, cb, nodes["scene->.cb->"]], (0, 3, 4, 5) if vk else (0, 1, 1, 1)),
        ("scene->.nested->", inner, index(nested, b, "container"),
         [nodes["scene->.nested->"]], (1, 0, 1, 2) if vk else (1, 0, 0, 0)),
    ):
        tex = sum(index(node, t) for node in origins) + index(nodes[path + ".tex"], t)
        samp = sum(index(node, s) for node in origins) + index(nodes[path + ".samp"], s)
        check((space, start, tex, samp) == expected, f"{path}: {(space, start, tex, samp)} expected {expected}")


def check_arrays(name, nodes, vk):
    root = nodes["scene->"]
    t, s = ("binding", "binding") if vk else ("t", "s")
    if name in ("multi", "flat"):
        simple_ranges(root, vk, [(TEXTURE, 1, 0), (TEXTURE, 12, 1), (TEXTURE, 1, 13), (SAMPLER, 1, 0)])
        array = nodes["scene->.tex"]
        check(index(array, t) == 1 and array["fieldRange"] == 1, array)
        dimensions = [(3, 4), (4, 1)] if name == "multi" else [(12, 1)]
        for length, stride in dimensions:
            check((array["length"], offset(array, t)["stride"]) == (length, 0 if vk else stride), array)
            array = nodes[array["path"] + "[]"]
        check(array["resource"] == "texture", array)
        check(index(nodes["scene->.first"], t) == 0 and index(nodes["scene->.last"], t) == (2 if vk else 13)
              and index(nodes["scene->.samp"], s) == (3 if vk else 0), root)
    elif name == "resources":
        simple_ranges(root, vk, [(TEXTURE, 1, 0), (TEXTURE, 3, 1), (SAMPLER, 3, 0), (TEXTURE, 1, 4)])
        mats = nodes["scene->.mats"]
        simple_ranges(mats, vk, [(TEXTURE, 3, 0), (SAMPLER, 3, 0)])
        check((mats["length"], mats["fieldRange"], index(mats, t)) == (3, 1, 1), mats)
        check(offset(mats, t)["stride"] == offset(mats, s)["stride"] == (0 if vk else 1), mats)
        check(index(nodes["scene->.first"], t) == 0 and index(nodes["scene->.last"], t) == (3 if vk else 4), root)
        check(index(mats, s) + index(nodes["scene->.mats[].samp"], s) == (2 if vk else 0), mats)
    else:
        mixed = name == "mixed"
        count = 3 if mixed else 1
        simple_ranges(root, vk, [(TEXTURE, 4 * count, 0), (SAMPLER, count, 0)])
        check(index(root, t) == (1 if vk else 0) and index(nodes["scene->.lead"]) == 0, root)
        path = "scene->.mats" if mixed else "scene->.item"
        item = nodes[path]
        check(index(item) == 16, item)
        if mixed:
            check((item["length"], offset(item)["stride"], offset(item, t)["stride"], offset(item, s)["stride"])
                  == (3, 32, 0 if vk else 4, 0 if vk else 1), item)
            path += "[]"
        simple_ranges(nodes[path], vk, [(TEXTURE, 4, 0), (SAMPLER, 1, 0)])
        check(index(nodes[path + ".tint"]) == 0 and index(nodes[path + ".rough"]) == 16, path)
        tex = nodes[path + ".tex"]
        check(tex["length"] == 4 and offset(tex, t)["stride"] == (0 if vk else 1), tex)
        check(index(nodes[path + ".samp"], s) == (1 if vk else 0), path)
        end = (112 if vk else 100) if mixed else (48 if vk else 36)
        check(index(nodes["scene->.end"]) == end, nodes["scene->.end"])


def check_case(name, layout):
    check(layout["entries"] == ["fragment:frag"], layout["entries"])
    nodes = {node["path"]: node for node in layout["nodes"]}
    vk = layout["target"] == "spirv"
    check(nodes["scene"]["kind"] == "parameterBlock" and nodes["scene->"]["typeName"] == "Root", name)
    if name == "data":
        check_data(nodes, vk)
    elif name == "Boundary":
        check_boundary_nodes(nodes, vk)
    else:
        check_arrays(name, nodes, vk)
    textures = {
        "data": (),
        "Boundary": ("value.tex", "cb->.tex", "nested->.tex"),
        "single": ("item.tex[]",),
        "mixed": ("mats[].tex[]",),
        "resources": ("first", "mats[].tex", "last"),
        "flat": ("first", "tex[]", "last"),
        "multi": ("first", "tex[][]", "last"),
    }
    for field in textures[name]:
        node = nodes["scene->." + field]
        check((node["resource"], node["scalar"], node["columns"], node["shape"], node["access"])
              == ("texture", "float32", 4, 2, "read"), node)


def check_cases(binary, base, target, backend):
    for name in ("Boundary", "data", "single", "flat", "resources", "multi", "mixed"):
        project = base / backend / name
        content = project / "content"
        module = f"Shaders/{name}.slang"
        (content / "Shaders").mkdir(parents=True)
        source = PROBE / module if name == "Boundary" else CASES / (name + ".slang")
        shutil.copyfile(source, content / module)
        doc = reflect_document(binary, target, content, module, project / "layout.json")
        if name == "Boundary":
            check_boundary(doc["layout"], target)
        exported = doc["targetLayout"]
        check_case(name, exported)
        if name in ("multi", "mixed"):
            print(target, name, "reflection only, array dimensions and ranges verified")
            continue
        assets = project / "assets"
        invoke(binary, binary.parent / (backend + "RenderBackend.dll"), content, assets)
        payload, _ = artifact(assets, backend)
        _, modules = decode_library(payload, target)
        check_case(name, modules[module])
        check(modules == {module: exported}, f"{target} {name}: library differs from reflection")
        print(target, name, "reflection and published layouts verified")


def run(bin_dir):
    binary = bin_dir.resolve() / "ShaderLibraryCompiler.exe"
    with tempfile.TemporaryDirectory(prefix="shader layout ") as work:
        base = Path(work)
        path = base / "generated/layout.json"
        for target, backend in TARGETS:
            check_scene(reflect(binary, target, SCENE, MODULE, path), target)
            check_cases(binary, base / "cases", target, backend)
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
            payload, _ = artifact(output, backend)
            _, modules = decode_library(payload, target)
            check_scene_nodes(modules[MODULE])
            print(target, "layout, deterministic output, failures and legacy build passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=DEFAULT_BIN)
    run(parser.parse_args().bin)
