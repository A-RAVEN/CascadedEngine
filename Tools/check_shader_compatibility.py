"""Verify linked Slang layout keys, binding maps and atomic shader library publication."""

import argparse
import json
from pathlib import Path
import shutil
import tempfile

from check_shader_layouts import MODULE, PROBE, fields, reflect
from shader_target_layouts import (DEFAULT_BIN, ROOT, SCENE, TARGETS, artifact, check, check_scene_nodes,
                                   decode_library, invoke, reflect_document)


COMPATIBLE = "Shaders/Compatible.slang"


def replace_once(source, old, new):
    check(source.count(old) == 1, f"Expected one fixture occurrence of {old!r}")
    return source.replace(old, new)


def write_shader(root, relative, source):
    path = root / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(source, encoding="utf-8")
    return path


def parameter_block(binary, target, content, module, output, name):
    path = output / f"{content.name}-{Path(module).stem}-{target}.json"
    layout = reflect(binary, target, content, module, path)
    node = fields(layout["parameters"])[name]["type"]
    check(node["kind"] == "parameterBlock" and node["element"]["kind"] == "struct",
          f"{target} {module}: expected a parameter block for {name}")
    key = node.get("layoutKey")
    check(type(key) is int and 0 < key < 2**64, f"{target} {module}: invalid layoutKey {key!r}")
    return node


def bindings(node):
    resources = fields(node["element"]["fields"])
    check(set(resources) == {"objects", "albedo", "linearSampler"}, f"Unexpected resources: {list(resources)}")
    result = {}
    for name, resource in resources.items():
        entries = resource.get("bindings")
        check(entries and all("category" in entry and "slot" in entry and entry.get("count") == 1
                              for entry in entries), f"Missing resource binding for {name}: {entries}")
        result[name] = entries
    return result


def check_resource_order(binary, workspace):
    source = (PROBE / COMPATIBLE).read_text(encoding="utf-8")
    texture = "    Texture2D<float4> albedo;"
    sampler = "    SamplerState linearSampler;"
    reordered = replace_once(source, f"{texture}\n{sampler}", f"{sampler}\n{texture}")
    content = workspace / "compatible"
    variant = "Shaders/Reordered.slang"
    write_shader(content, COMPATIBLE, source)
    write_shader(content, variant, reordered)
    for target, _ in TARGETS:
        original = parameter_block(binary, target, content, COMPATIBLE, workspace / "reflection", "probe")
        changed = parameter_block(binary, target, content, variant, workspace / "reflection", "probe")
        for label, node in (("original", original), ("reordered", changed)):
            print(f"{target} Compatible {label} key={node['layoutKey']:016x} bindings="
                  f"{json.dumps(bindings(node), sort_keys=True)}")
        check(original["layoutKey"] != changed["layoutKey"], f"{target}: resource reordering kept the layout key")


def check_texture_results(binary, workspace):
    source = (ROOT / "Samples/RenderGallery/CAResources/Shaders/Sprite.slang").read_text(encoding="utf-8")
    content = workspace / "textures"
    keys = {}
    for token, scalar, width in (("float4", "float32", 4), ("uint4", "uint32", 4),
                                 ("int4", "int32", 4), ("float", "float32", 1)):
        module = f"Shaders/Sprite{token}.slang"
        variant = replace_once(source, "Texture2D<float4>", f"Texture2D<{token}>")
        if width == 1:
            variant = replace_once(variant, "return sprite.image.Load(int3(texel, 0));",
                                   "return float4(sprite.image.Load(int3(texel, 0)), 0, 0, 1);")
        write_shader(content, module, variant)
        for target, _ in TARGETS:
            block = parameter_block(binary, target, content, module, workspace / "reflection", "sprite")
            texture = fields(block["element"]["fields"])["image"]["type"]
            check((texture.get("resultScalar"), texture.get("resultColumns")) == (scalar, width),
                  f"{target} {token}: unexpected texture result {texture}")
            check(keys.setdefault(token, block["layoutKey"]) == block["layoutKey"],
                  f"{token}: texture keys differ across targets")
    check(len(set(keys.values())) == len(keys), f"Texture layouts aliased: {keys}")
    print(f"SPIR-V and DXIL texture result keys: {keys}")


def scene_variants():
    source = (SCENE / MODULE).read_text(encoding="utf-8")
    check(source.count("SceneParameters") == 2, "Expected SceneParameters declaration and reference")
    color = replace_once(source, "return float4(vertex.color, 1);",
                         "return float4(vertex.color * float3(0.25, 0.5, 0.75), 1);")
    major = replace_once(source, "float4x4 model;", "column_major float4x4 model;")
    drift = replace_once(source, "    float4x4 model;\n    float4 tint;", "    float4 tint;\n    float4x4 model;")
    return {
        MODULE: source,
        "Shaders/Renamed.slang": source.replace("SceneParameters", "RenamedSceneParameters"),
        "Shaders/ColorOnly.slang": color,
        "Shaders/ColumnMajor.slang": major,
        "Shaders/FieldDrift.slang": drift,
    }


def write_scene(root, variants):
    for module, source in variants.items():
        write_shader(root, module, source)
    shutil.copyfile(SCENE / "Shaders/CameraData.hslang", root / "Shaders/CameraData.hslang")


def check_scene_keys(binary, workspace, variants):
    content = workspace / "scene"
    write_scene(content, variants)
    base_keys = {}
    for target, _ in TARGETS:
        keys = {}
        for module in variants:
            node = parameter_block(binary, target, content, module, workspace / "reflection", "sceneParams")
            keys[Path(module).stem] = node["layoutKey"]
        print(f"{target} SceneColor " + " ".join(f"{name}={key:016x}" for name, key in keys.items()))
        base = keys["SceneColor"]
        check(base == keys["Renamed"] == keys["ColorOnly"], f"{target}: compatible SceneColor variants differ")
        check(base != keys["ColumnMajor"], f"{target}: changing model matrix major kept the layout key")
        check(base != keys["FieldDrift"], f"{target}: changing SceneObject field order kept the layout key")
        base_keys[target] = base
    check(base_keys["spirv"] == base_keys["dxil"], f"SceneColor layout keys differ across targets: {base_keys}")


def check_publication(binary, workspace, variants):
    for target, backend in TARGETS:
        project = workspace / backend
        content = project / "CAResources"
        assets = project / "CAAssets"
        dll = binary.parent / f"{backend}RenderBackend.dll"
        filename = f"{backend}ShaderLibrary.shLib"
        library = assets / filename
        manifest = project / "CAAssets.shader-manifests" / f"{filename}.manifest"
        command = (dll, content, assets)

        write_scene(content, {MODULE: variants[MODULE]})
        invoke(binary, *command)
        single_library, _ = artifact(assets, backend)

        alternate = "Shaders/AlternateScene.slang"
        second = write_shader(content, alternate, variants["Shaders/ColorOnly.slang"])
        invoke(binary, *command)
        compatible = artifact(assets, backend)
        check(compatible[0] != single_library, f"{backend}: adding a same-layout module did not publish a new library")
        _, modules = decode_library(compatible[0], target)
        check(set(modules) == {MODULE, alternate}, f"{backend}: compatible module missing")

        def check_drift(previous, changed):
            message = invoke(binary, *command, success=False)
            conflict = [line.strip() for line in message.splitlines() if "layout conflict" in line.casefold()]
            check(conflict, f"{backend}: missing layout conflict diagnostic\n{message[-1800:]}")
            detail = " ".join(conflict)
            check(Path(changed).stem in detail and any(Path(name).stem in detail for name in modules if name != changed)
                  and ("sceneParams" in detail or "SceneParameters" in detail),
                  f"{backend}: conflict missing module or block path: {detail}")
            check((library.read_bytes(), manifest.read_bytes()) == previous,
                  f"{backend}: rejected import replaced its prior library or manifest")
            print(f"{backend}: prior library and manifest preserved on rejection")
            print("\n".join(conflict))

        drift = "Shaders/FieldDrift.slang"
        second.write_text(variants[drift], encoding="utf-8")
        check_drift(compatible, alternate)
        second.write_text(variants["Shaders/ColorOnly.slang"], encoding="utf-8")
        column = "Shaders/ColumnMajor.slang"
        write_shader(content, column, variants[column])
        invoke(binary, *command)
        previous = artifact(assets, backend)
        _, modules = decode_library(previous[0], target)
        check(set(modules) == {MODULE, alternate, column}, f"{backend}: missing matrix variant")
        for name, layout in modules.items():
            check_scene_nodes(layout, "column" if name == column else "row")
            reflected = reflect_document(binary, target, content, name, project / "layout.json")
            check(layout == reflected["targetLayout"], f"{backend} {name}: lost per-module layout")
        print(f"{backend}: same-layout and column-major variants published together")

        write_shader(content, drift, variants[drift])
        check_drift(previous, drift)


def check_unknown_between_variants(binary, workspace):
    # ConstantBuffer does not get the legacy ParameterBlock layoutKey.
    # A known A and an unkeyed instance of the same type must not hide a
    # third declaration that changes field semantics without changing size.
    source = """struct Payload {{ {scalar} marker; }};
{container}<Payload> params;
[shader("fragment")] float4 frag() : SV_Target {{ return float4(params.marker, 0, 0, 1); }}
"""
    for target, backend in TARGETS:
        project = workspace / ("merge-" + backend)
        content = project / "Content"
        assets = project / "assets"
        command = (binary.parent / f"{backend}RenderBackend.dll", content, assets)
        for name, container in (("A", "ParameterBlock"), ("Middle", "ConstantBuffer"), ("Z", "ParameterBlock")):
            shader = f"Shaders/{name}.slang"
            write_shader(content, shader, source.format(scalar="float", container=container))
            doc = reflect_document(binary, target, content, shader, project / "check.json")
            ty = doc["layout"]["parameters"][0]["type"]
            check(ty["kind"] == container[0].lower() + container[1:], ty)
            check(bool(ty.get("layoutKey")) == (name != "Middle"), ty)
        invoke(binary, *command)
        previous = artifact(assets, backend)
        write_shader(content, "Shaders/Z.slang", source.format(scalar="int", container="ParameterBlock"))
        message = invoke(binary, *command, success=False)
        check("layout conflict" in message and "Payload" in message, message[-1300:])
        check(previous == artifact(assets, backend), f"{backend}: unkeyed merge replaced valid output")
        print(backend, "known / unkeyed / incompatible declaration rejected without publication")
        # A by-value struct is publicly queryable even without its own legacy key.
        nested = """struct Payload { float marker; };
struct Outer { Payload child; };
ParameterBlock<Outer> params;
[shader("fragment")] float4 frag() : SV_Target { return float4(params.child.marker, 0, 0, 1); }
"""
        write_shader(content, "Shaders/Z.slang", nested)
        invoke(binary, *command)
        previous = artifact(assets, backend)
        write_shader(content, "Shaders/Z.slang", nested.replace("float marker", "int marker"))
        message = invoke(binary, *command, success=False)
        check("layout conflict" in message and "Payload" in message and "Z.slang" in message, message[-1300:])
        check(previous == artifact(assets, backend), f"{backend}: nested conflict replaced valid output")
        print(backend, "conflicting nested public declaration rejected without publication")


def run(bin_dir):
    bin_dir = bin_dir.resolve()
    binary = bin_dir / "ShaderLibraryCompiler.exe"
    required = [binary, *(bin_dir / f"{backend}RenderBackend.dll" for _, backend in TARGETS)]
    missing = [str(path) for path in required if not path.is_file()]
    check(not missing, f"Missing compiler or backend binaries: {', '.join(missing)}")
    with tempfile.TemporaryDirectory(prefix="shader compatibility ") as work:
        workspace = Path(work)
        check_resource_order(binary, workspace)
        check_texture_results(binary, workspace)
        variants = scene_variants()
        check_scene_keys(binary, workspace, variants)
        check_publication(binary, workspace, variants)
        check_unknown_between_variants(binary, workspace)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=DEFAULT_BIN)
    run(parser.parse_args().bin)
