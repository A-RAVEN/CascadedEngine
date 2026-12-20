"""Check the exact programs referenced by independent single-module libraries."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
from unittest.mock import patch

from check_shader_layouts import CASES, check_case
from check_typed_project import check_managed, check_native, snapshot
from generate_shader_parameters import run as generate
from shader_target_layouts import DEFAULT_BIN, TARGETS, artifact, check, decode_library, reflect_document

VUID = "VUID-StandaloneSpirv-UniformConstant-04655"


def command(args, log, success=True):
    result = subprocess.run(args, cwd=Path(args[0]).parent if Path(args[0]).is_absolute() else None,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
    log.write_bytes((subprocess.list2cmdline(args) + f"\nexit {result.returncode}\n").encode() + result.stdout)
    text = result.stdout.decode("utf8", "replace")
    check((result.returncode == 0) == success, f"{log}: {text[-1200:]}")
    return text


def program(prefix, module, name, captured, vk):
    # shLib-v2 prefix. Read the file key and entry table, then resolve the
    # actual program record by its 32-byte key. No scan for code magic.
    offset = 0

    def take(count):
        nonlocal offset
        part = prefix[offset:offset+count]
        check(len(part) == count, "truncated program table")
        offset += count
        return part

    def count():
        return struct.unpack("<Q", take(8))[0]

    check(count() == 1 and take(count()).decode() == module.removesuffix(".slang"), "wrong file key")
    take(count())  # optional repeated path
    mapping = {}
    for _ in range(count()):
        label = take(count()).decode()
        check(label not in mapping, f"duplicate entry {label}")
        mapping[label] = take(count()), take(1)
    check(set(mapping) == {p.name.split(".")[1] for p in captured.parent.glob("*.bin")}, mapping)
    digest, stage = mapping[name]
    check(stage == {"vert": b"\x00", "frag": b"\x04"}[name], name)
    key = struct.pack("<Q", 32) + digest + stage
    check(prefix.count(key, offset) == 1, f"unresolved program {name}")
    offset = prefix.index(key, offset) + len(key)
    code = take(count() * (4 if vk else 1))
    check(hashlib.sha256(code).digest() == digest and code == captured.read_bytes(), f"changed bytes {name}")
    print("program", module, name, len(code), digest.hex())
    return code


def spirv(name, text):
    constants, pointers, arrays, types, location, loads, samples = {}, {}, {}, {}, {}, {}, {}
    sets, bindings, used = {}, {}, []
    for line in text.splitlines():
        fields = line.split()
        if len(fields) < 4:
            continue
        if fields[0] == "OpDecorate" and fields[2] in ("DescriptorSet", "Binding"):
            (sets if fields[2] == "DescriptorSet" else bindings)[fields[1]] = int(fields[3])
        if fields[1] != "=":
            continue
        result, _, op, *a = fields
        if op == "OpConstant" and a[1].isdigit():
            constants[result] = int(a[1])
        elif op == "OpTypeArray":
            arrays[result] = (a[0], constants[a[1]])
        elif op == "OpTypePointer":
            pointers[result] = a[1]
        elif op == "OpVariable" and a[1] == "UniformConstant":
            types[result] = pointers[a[0]]
            location[result] = (bindings[result], 0)
        elif op in ("OpAccessChain", "OpInBoundsAccessChain") and a[1] in location:
            check(len(a) == 3, f"unflattened {line}")
            location[result] = (bindings[a[1]], constants[a[2]])
        elif op == "OpLoad" and a[1] in location:
            loads[result] = location[a[1]]
        elif op == "OpSampledImage":
            samples[result] = (loads[a[1]], loads[a[2]])
        elif op.startswith("OpImageSample"):
            used.append(samples[a[1]])
    sizes = {}
    for variable, ty in types.items():
        element, length = arrays.get(ty, (ty, 1))
        binding = bindings[variable]
        check(sets[variable] == 0 and element not in arrays and binding not in sizes, variable)
        sizes[binding] = length
    if name == "mixed":
        wanted = {1: 12, 2: 3}
        pairs = [((1, 9), (2, 2)), ((1, 3), (2, 0))]
        check("ArrayStride 32" in text and "2 Offset 112" in text, "changed mixed ordinary data")
    elif name == "resources":
        wanted = {0: 1, 1: 3, 2: 3, 3: 1}
        pairs = [((0, 0), (2, 1)), ((1, 2), (2, 2)), ((1, 0), (2, 0)), ((3, 0), (2, 1))]
    else:
        wanted = {0: 1, 1: 12, 2: 1, 3: 1}
        pairs = [(slot, (3, 0)) for slot in ((0, 0), (1, 9), (1, 3), (2, 0))]
    check(sizes == wanted and sorted(used) == sorted(pairs), (name, sizes, used))
    print("SPIR-V", name, sizes, used)


def dxil(name, text):
    labels = {}
    for match in re.finditer(r"(%[\w.]+) = call .*?@dx.op.createHandle\(i32 57, i8 (\d+), i32 \d+, i32 (\d+),", text):
        labels[match[1]] = (int(match[2]), int(match[3]))
    uses = re.findall(r"@dx.op.sample.f32\(i32 60, %dx.types.Handle (%[\w.]+), %dx.types.Handle (%[\w.]+)", text)
    pairs = [(labels[a], labels[b]) for a, b in uses]
    expected = {"multi": [(0, 0), (10, 0), (4, 0), (13, 0)], "mixed": [(9, 2), (3, 0)],
                "resources": [(0, 1), (3, 2), (1, 0), (4, 1)]}
    check(sorted(pairs) == sorted(((0, t), (3, s)) for t, s in expected.get(name, expected["multi"])), pairs)
    first = 0 if name == "mixed" else 1
    width = 3 if name == "resources" else 12
    check(re.search(rf"^; scene_\S*tex_0\s+texture.*\bt{first}\s+{width}\s*$", text, re.M), name)
    print("DXIL", name, pairs)


def publish(binary, folder, name, module, target, backend):
    vk = target == "spirv"
    case = folder / backend
    case.mkdir()
    content, assets = folder / "Content", case / "assets"
    doc = reflect_document(binary / "ShaderLibraryCompiler.exe", target, content, module, case / "layout.json")
    command([binary / "ShaderSpirvProbe.exe", "--capture", binary / (backend + "RenderBackend.dll"),
             content, assets, case / "capture"], case / "import.log")
    payload, _ = artifact(assets, backend)
    prefix, layouts = decode_library(payload, target)
    check(layouts == {module: doc["targetLayout"]}, f"{name}: layout changed")
    if name != "rollback":
        check_case(name, layouts[module])
    entries = sorted((case / "capture").glob("*.bin"))
    check([p.name for p in entries] == (["0.vert.bin", "1.frag.bin"] if name == "rollback" else ["0.frag.bin"]), entries)
    for captured in entries:
        label = captured.name.split(".")[1]
        output = case / (label + "." + target)
        output.write_bytes(program(prefix, module, label, captured, vk))
        if vk:
            command(["spirv-val", "--target-env", "vulkan1.3", output], case / (label + ".val"))
            text = command(["spirv-dis", output], case / (label + ".asm"))
        else:
            text = command(["dxc", "-dumpbin", output], case / (label + ".asm"))
        if name != "rollback":
            (spirv if vk else dxil)(name, text)


def project(binary, folder, name, module):
    manifest = folder / "ShaderParameters.json"
    manifest.write_text(json.dumps(dict(version=2, root="Content", namespace="Cases",
        output="Managed/Library.g.cs", nativeOutput="Native/Library.g.h",
        shaders=[{"module": module, "class": "Drawing"}])), encoding="utf8")
    generate(manifest, binary)
    generate(manifest, binary, check=True)
    if name != "rollback":
        field = "scene.tex" if name == "multi" else "scene.mats"
        path = field + ("[i][j]" if name == "multi" else "[i].tex[j]")
        cs = """using Cases;
using Scripting.Generated.Bindings.GraphicsBackend;
internal static class Test {
    internal static void Bind(Drawing.Scene scene, GPUTexture texture) {
        for (int i=0; i<3; ++i) for (int j=0; j<4; ++j) FIELD = texture;
    }
}"""
        cpp = """#include "Library.g.h"
void Bind(Cases::Drawing::Scene& scene, castl::shared_ptr<graphics_backend::GPUTexture> texture) {
    for (int i=0; i<3; ++i) for (int j=0; j<4; ++j) FIELD = texture;
}"""
        check_managed(folder / "Content/Managed", binary, False, cs.replace("FIELD",
                      path.replace(".tex", ".Tex").replace(".mats", ".Mats")))
        check_native(folder / "Content/Native", binary, cpp.replace("FIELD", path), negative=False)
        print("PASS independent project", name, path)
    return manifest


def rejection(binary, folder, manifest, invalid):
    case = folder / "Vulkan"
    files = [case / "assets/VulkanShaderLibrary.shLib",
             case / "assets.shader-manifests/VulkanShaderLibrary.shLib.manifest",
             folder / "Content/Managed/Library.g.cs", folder / "Content/Native/Library.g.h"]
    before = snapshot(files)
    check(all(before.values()), "missing positive controls")
    probe = binary / "ShaderSpirvProbe.exe"
    text = command([probe, "--capture", binary / "VulkanRenderBackend.dll", folder / "Content",
                    case / "assets", case / "invalid", invalid], case / "reject.log", False)
    check("Shaders/rollback.slang" in text and "entry frag" in text and VUID in text, text[-1500:])
    check((case / "invalid/0.vert.bin").read_bytes() == (case / "capture/0.vert.bin").read_bytes()
          and (case / "invalid/1.frag.bin").read_bytes() == invalid.read_bytes(), "wrong injected program")
    check(snapshot(files) == before, "failed import modified outputs")
    for label, substitute, diagnostic in (
            ("mismatched", folder.parent / "mixed/Vulkan/frag.spirv", "SPIR-V descriptor mismatch"),
            ("wrong-entry", case / "vert.spirv", "SPIR-V entry name or stage mismatch")):
        # Both substitutes are independently valid programs extracted from
        # published libraries. Only their relationship to the candidate is wrong.
        log = command([probe, "--capture", binary / "VulkanRenderBackend.dll", folder / "Content",
                       case / "assets", case / label, substitute], case / (label + ".log"), False)
        check("Shaders/rollback.slang" in log and "entry frag" in log and diagnostic in log, log[-1500:])
        check((case / label / "0.vert.bin").read_bytes() == (case / "capture/0.vert.bin").read_bytes()
              and (case / label / "1.frag.bin").read_bytes() == substitute.read_bytes(), label)
        check(snapshot(files) == before, f"modified outputs after {label}")
        print("PASS refused", label, diagnostic)
    # Inject the same real validation failure at the external compiler
    # boundary of the Python project generator. Do not modify engine binaries.
    invoke = subprocess.run
    for readonly in (False, True):
        seen = []

        def reject_reflection(args, **kwargs):
            check(args[1:3] == ["--reflect", "spirv"] and args[4] == "Shaders/rollback.slang", args)
            with (case / f"generator-{readonly}.log").open("wb") as log:
                for i, filename in enumerate(("0.vert.bin", "1.frag.bin")):
                    seen.append(filename)
                    invoke([probe, "--validate", case / "invalid" / filename], stdout=log,
                           stderr=subprocess.STDOUT, timeout=30, check=True)
                    check(i == 0, "invalid second entry accepted")

        with patch("subprocess.run", reject_reflection):
            try:
                generate(manifest, binary, check=readonly)
                raise AssertionError("generator accepted failed validation")
            except ValueError as error:
                check("Shaders/rollback.slang" in str(error) and "1.frag.bin" in str(error), error)
        check(len(seen) == 2 and VUID in (case / f"generator-{readonly}.log").read_text(encoding="utf8"),
              "missing second-entry diagnostic")
        check(snapshot(files) == before, "generation failure modified outputs")
    print("PASS valid first entry, invalid second entry, unchanged library, manifest and both generated files")


def run(binary, folder, invalid):
    folder.mkdir(parents=True, exist_ok=False)
    for name in ("flat", "resources", "multi", "mixed", "rollback"):
        root = folder / name
        module = f"Shaders/{name}.slang"
        path = root / "Content" / module
        path.parent.mkdir(parents=True)
        shutil.copyfile(CASES.parent / "Draw/S12Multi.slang" if name == "rollback" else CASES / path.name, path)
        for target, backend in TARGETS:
            publish(binary, root, name, module, target, backend)
        if name in ("multi", "mixed", "rollback"):
            manifest = project(binary, root, name, module)
            if name == "rollback":
                rejection(binary, root, manifest, invalid)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=DEFAULT_BIN)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--invalid", type=Path, required=True, help="original Slang multi fragment (04655)")
    args = parser.parse_args()
    run(args.bin.resolve(), args.results.resolve(), args.invalid.resolve(strict=True))
