"""Compile and execute the real CPU record writers. The byte oracle uses no codegen offsets."""
import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from xml.sax.saxutils import escape

from check_shader_layouts import CASES, DEFAULT_BIN, PROBE, ROOT, SCENE, check, check_data
from CodeGen import typed_model, writer_cpp, writer_cs

FIXTURES = PROBE.parent / "Writers"
TARGETS = ("spirv", "dxil")
# Slang spelling, logical scalar, Python little-endian format, and two bit-distinct samples.
WIDTHS = [
    ("int8_t", "int8", "b", (-117, 98)),
    ("uint8_t", "uint8", "B", (225, 89)),
    ("int16_t", "int16", "h", (-31092, 10239)),
    ("uint16_t", "uint16", "H", (61801, 40037)),
    ("half", "float16", "e", (-3.75, 17.125)),
    ("int", "int32", "i", (-123456789, 987654321)),
    ("uint", "uint32", "I", (3012345678, 4098765432)),
    ("float", "float32", "f", (-0.625, 140.25)),
    ("int64_t", "int64", "q", (-8000000000123456789, 7000000000987654321)),
    ("uint64_t", "uint64", "Q", (18000000000123456789, 15000000000987654321)),
    ("double", "float64", "d", (-1.000000000001, 4294967296.125)),
]


class Batch:
    """Two CPU records and a byte address for each scalar, including nested array lanes."""
    def __init__(self, record, stride):
        self.record = record
        self.stride = stride
        self.expected = bytearray(stride * 2)
        self.fields = {}
        self.cpp = []
        self.cs = []

    def put(self, index, offset, path, value, fmt="f", component=None):
        pos = index * self.stride + offset
        raw = struct.pack("<" + fmt, value)
        check(0 <= offset <= self.stride - len(raw), path)
        check(all(i not in self.fields for i in range(pos, pos + len(raw))), path)
        for i in range(pos, pos + len(raw)):
            self.fields[i] = f"[{index}].{path}"
        self.expected[pos:pos+len(raw)] = raw
        member = ".".join(p[0].upper() + p[1:] for p in path.split("."))
        if component is not None:
            path += f"[{component}]"
            if component < 4 and fmt == "f":
                member += "." + "XYZW"[component]
            else:
                member += f"[{component}]"
        if fmt == "e":
            cpp, cs = f"{{{int.from_bytes(raw, 'little')}}}", f"(System.Half)({value}f)"
        elif type(value) is bool:
            cpp = cs = str(value).lower()
        else:
            cpp = cs = str(float(value) if fmt == "f" else value) + {"f": "f", "I": "u", "q": "L", "Q": "UL"}.get(fmt, "")
            if fmt in ("q", "Q"):
                cpp += "L"
        self.cpp.append(f"rows[{index}].{path} = {cpp};")
        self.cs.append(f"rows[{index}].{member} = {cs};")

    def vector(self, index, offset, path, values, fmt="f"):
        for lane, value in enumerate(values):
            self.put(index, offset + 4 * lane, path, value, fmt, lane)

    def matrix(self, index, offset, path, pitch, values, column=False):
        for i, value in enumerate(values):
            if len(values) == 16:
                # CPU row-vector transforms are read by Slang as mul(M, v).
                row, col = i % 4, i // 4
            else:
                row, col = divmod(i, 3)
            outer, lane = (col, row) if column else (row, col)
            self.put(index, offset + outer * pitch + 4 * lane, f"{path}[{i}]", value)
            if len(values) == 16:
                self.cs[-1] = self.cs[-1].replace(f"[{i}] =", f".M{col+1}{row+1} =")


def floats(start, count):
    return [start + j + 0.25 for j in range(count)]


def probe(vk):
    out = Batch("ProbeData", 160 if vk else 140)
    for i, base in enumerate((0, -100)):
        out.matrix(i, 0, "transform", 16, floats(base, 16))
        out.vector(i, 64, "tint", floats(base + 16, 4))
        for j in range(3):
            out.vector(i, 80 + 8*j, f"samples[{j}]", floats(base + 20 + 2*j, 2))
        out.matrix(i, 112 if vk else 104, "axes", 16 if vk else 12, floats(base + 26, 6))
        pair = 144 if vk else 128
        out.vector(i, pair, "pair.uv", floats(base + 32, 2))
        out.put(i, pair + 8, "pair.weight", base + 34.25)
    return out


def tree(vk, constant):
    # size, nodes, node stride, leaves, leaf stride, b, basis, matrix stride, tail, end
    if vk:
        layout = 416, 16, 128, 16, 32, 16, 80, 16, 112, 400
    elif constant:
        layout = 260, 16, 80, 16, 16, 4, 48, 16, 76, 256
    else:
        layout = 200, 4, 64, 4, 16, 4, 36, 12, 60, 196
    size, nodes, step, leaves, leaf_step, b, basis, pitch, tail, end = layout
    out = Batch("Tree", size)
    for i, base in enumerate((0, -100)):
        out.put(i, 0, "prefix", base + 0.25)
        for j in range(3):
            name, start, v = f"nodes[{j}]", nodes + step*j, base + 16*j + 1
            out.put(i, start, name + ".head", v + 0.25)
            for k in range(2):
                leaf, at = name + f".leaves[{k}]", start + leaves + k * leaf_step
                out.put(i, at, leaf + ".a", v + 1.25 + 4*k)
                out.vector(i, at + b, leaf + ".b", floats(v + 2 + 4*k, 3))
            out.matrix(i, start + basis, name + ".basis", pitch, floats(v + 9, 6))
            out.put(i, start + tail, name + ".tail", v + 15.25)
        out.put(i, end, "end", base + 49.25)
    return out


def compatible():
    out = Batch("ProbeData", 128)
    for i, base in enumerate((0, -100)):
        for j in range(3):
            out.vector(i, 16*j, f"samples[{j}]", floats(base + 4*j, 4))
        out.matrix(i, 48, "nested.basis", 16, floats(base + 12, 16), column=True)
        out.vector(i, 112, "nested.tint", floats(base + 28, 4))
    return out


def mixed(vk):
    out = Batch("MixedData", 256 if vk else 188)
    for i, base in enumerate((0, -100)):
        out.put(i, 0, "enabled", i == 1, "I")
        out.vector(i, 16 if vk else 4, "delta", [-251-i, 325+i, -496+i], "i")
        out.put(i, 28 if vk else 16, "mask", 0xabcd0102 + i, "I")
        for j in range(2):
            for k in range(3):
                n = 3*j + k
                offset = 32 + n*32 if vk else 20 + n*24
                out.matrix(i, offset, f"frames[{j}][{k}]", 16 if vk else 12, floats(base + 6*n, 6))
        out.matrix(i, 224 if vk else 164, "basis", 8, floats(base + 36, 6), column=True)
    return out


def width(fmt, values):
    position = max(4, struct.calcsize("<" + fmt))
    out = Batch("WidthData", 2 * position)
    for i, value in enumerate(values):
        out.put(i, 0, "payload", value, fmt)
        out.put(i, position, "flag", i == 0, "I")
    return out


TRANSFORMS = {
    "Camera": [
        [1, 3, 5, 7, -2, 4, 8, 11, 9, -6, 12, 10, 14, 18, 19, 23],
        [9, 4, 7, -3, 8, 12, 13, 1, 17, -2, 10, 5, 20, 22, 15, 16],
    ],
    "ObjectData": [
        [2, 3, 4, 0, 5, 6, -7, 0, 8, 9, 11, 0, 13, -17, 19, 1],
        [3, -4, 5, 0, -6, 8, 9, 0, 11, 12, 15, 0, 16, 17, 18, 1],
    ],
}


def mesh(site):
    camera = site == "Camera"
    out = Batch("CameraData", 64) if camera else Batch("SceneObject", 80)
    for i, matrix in enumerate(TRANSFORMS[site]):
        out.matrix(i, 0, "viewProjMatrix" if camera else "model", 16, matrix)
        if not camera:
            out.vector(i, 64, "tint", floats(101*i, 4))
    return out


def run_command(args, cwd, log, optional_width=None):
    result = subprocess.run(args, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
    log.write_bytes((subprocess.list2cmdline(args) + f"\nexit {result.returncode}\n").encode() + result.stdout)
    if result.returncode:
        output = result.stdout.decode("utf8", "replace")
        if (optional_width and optional_width in output and
                (re.search(r"not (?:supported|available)|unsupported|requires? (?:a )?capabilit", output, re.I)
                 or f"unknown type name '{optional_width}'" in output)):
            print(f"UNSUPPORTED {log.stem} {optional_width}, diagnostic in {log}")
            return False
        raise RuntimeError(f"{log}\n{output[-3000:]}")
    return True


def single_target(name, target, doc):
    # Only used if one compiler target rejects a width. Keep the sole real
    # layout intact and never represent it as a dual-target project.
    from CodeGen import writer_model as wm
    path = doc["module"]
    check(doc["target"] == doc["targetLayout"]["target"] == target, path)
    rows = [n for n in doc["targetLayout"]["nodes"] if n["path"].startswith("scene->")]
    nodes = {}
    for raw in rows:
        keys = ("path", "name", "kind", "typeName", "scalar", "resource", "access",
                "shape", "rows", "columns", "length")
        node = typed_model.Node(*(raw[k] for k in keys), [], {target: raw})
        if raw["path"] != "scene->":
            parent = doc["targetLayout"]["nodes"][raw["parent"]]["path"]
            nodes[parent].children.append(node)
        nodes[node.path] = node
    root = nodes["scene->"]
    block = typed_model.Block("scene", root, b"", "", {target: rows})
    (field, node, buffer, key), = wm.sites(root)
    size = node.physical[target]["size"]
    stride = buffer.physical[target]["elementStride"]
    direct = wm.validate(node, target) and size == stride
    writer = wm.Writer("Write0", node, target, size, stride, direct, wm.physical(node, target, stride))
    block.sites.append(wm.Site(field, node, True, key, {target: writer}))
    return [typed_model.Module(name, path, [block])]


def fixtures(folder):
    yield "LayoutProbe", PROBE / "Shaders/LayoutProbe.slang", {"Objects": probe}, None
    yield "Data", CASES / "data.slang", {"Items": lambda v: tree(v, False),
                                       "Constants": lambda v: tree(v, True)}, None
    yield "Mesh", SCENE / "Shaders/SceneColor.slang", {
        "Camera": lambda v: mesh("Camera"), "ObjectData": lambda v: mesh("ObjectData")}, None
    yield "Compatible", PROBE / "Shaders/Compatible.slang", {"Objects": lambda v: compatible()}, None
    yield "Mixed", FIXTURES / "Mixed.slang", {"Items": mixed}, None
    for spelling, scalar, fmt, values in WIDTHS:
        name = "Width_" + scalar
        source = folder / (name + ".slang")
        source.write_text(f"""struct WidthData {{ {spelling} payload; bool flag; }};
struct WidthParameters {{ StructuredBuffer<WidthData> items; }};
ParameterBlock<WidthParameters> scene;
[shader("fragment")]
float4 frag(float2 uv : TEXCOORD0) : SV_Target {{
    WidthData item = scene.items[uint(uv.x > 0.5)];
    return float4(float(item.payload), item.flag ? 1.0 : 0.0, uv);
}}
""", encoding="utf8")
        optional = spelling if fmt not in ("i", "I", "f") else None
        yield name, source, {"Items": lambda v, f=fmt, a=values: width(f, a)}, optional


def reflect(binary, folder, name, source, optional):
    compiler = binary / "ShaderLibraryCompiler.exe"
    module = "Shaders/" + source.name
    root = folder / "Content"
    (root / "Shaders").mkdir(exist_ok=True, parents=True)
    shutil.copyfile(source, root / module)
    if name == "Mesh":
        shutil.copyfile(source.with_name("CameraData.hslang"), root / "Shaders/CameraData.hslang")
    docs = {}
    for target in TARGETS:
        path = folder / f"{name}-{target}.json"
        args = [compiler, "--reflect", target, root, module, path]
        if not run_command(args, binary, path.with_suffix(".log"), optional):
            continue
        doc = json.loads(path.read_bytes())
        nodes = {n["path"]: n for n in doc["targetLayout"]["nodes"]}
        if name == "Data":
            check_data(nodes, target == "spirv")
        if name.startswith("Width_"):
            scalar = nodes["scene->.items[record].payload"]["scalar"]
            check(name == "Width_" + scalar, f"{target} {name} reflected as {scalar}")
        docs[target] = doc
    if len(docs) == 1:
        return single_target(name, *next(iter(docs.items())))
    return typed_model.build([(name, docs["spirv"], docs["dxil"])]) if docs else []


def calls(name, site, target, batch, factory):
    ns = "Test" + name
    tag = f"{name}-{site.name}-{target}" + ("-factory" if factory else "")
    writer = site.writers[target]
    check(writer.stride == batch.stride and site.node.typeName == batch.record,
          f"{tag}: {site.node.typeName} stride {writer.stride}, expected {batch.record} stride {batch.stride}")
    method = f"{ns}.ShaderWriters_{name}.{writer.name}"
    cpp_type, cs_type = ns + "::" + batch.record, ns + "." + batch.record
    cpp = ["{", f"std::array<{cpp_type}, 2> rows{{}};", *batch.cpp]
    cs = ["{", f"var rows = new {cs_type}[2];", *batch.cs]
    if factory:
        args = "x.model, x.tint" if site.name == "ObjectData" else "x.viewProjMatrix"
        fields = "x.Model, x.Tint" if site.name == "ObjectData" else "x.ViewProjMatrix"
        cpp.append(f"for (auto& x : rows) x = {cpp_type}::Create({args});")
        cs.append(f"rows = System.Array.ConvertAll(rows, x => {cs_type}.Create({fields}));")
    elif name == "Mesh":
        cs.append(f'SaveLegacy("{tag}.legacy", rows);')
    cpp.extend([f'capture("{tag}.cpp.bin", rows, {batch.stride}, {method.replace(".", "::")});', "}"])
    cs.extend([f'Save("{tag}.cs.bin", rows, {batch.stride}, {method});', "}"])
    return tag, "\n".join(cpp), "\n".join(cs)


def generate(binary, folder):
    h, cs, cpp_calls, cs_calls, cases = [], [], [], [], {}
    for name, source, expected, optional in fixtures(folder):
        modules = reflect(binary, folder, name, source, optional)
        if not modules:
            continue
        ns = "Test" + name
        native = writer_cpp.CppWriters(ns, modules, set()).emit()
        h.append(native)
        block, = modules[0].blocks
        if len(block.targets) == 2 and (name in ("Data", "Mixed", "LayoutProbe") or name.startswith("Width_")):
            run_command([sys.executable, "-B", ROOT / "Tools/CodeGen/shader_parameters.py",
                         "--spirv", f"{name}-spirv.json", "--dxil", f"{name}-dxil.json",
                         "--namespace", ns, "--class-name", name, "--output", f"{name}.g.cs"],
                        folder, folder / (name + "-cli.log"))
        else:
            managed = "\n".join(writer_cs.Writers(ns, modules, set()).declarations())
            cs.append(f"namespace {ns} {{\n{managed}\n}}")
        check(sorted(expected) == sorted(s.name for s in block.sites), f"missing writer site in {name}")
        for site in block.sites:
            if name == "Compatible":
                methods = {w.name for w in site.writers.values()}
                check(len(methods) == 1 and all(w.direct for w in site.writers.values()), methods)
                for body, copy in ((native, "memcpy(destination.data(), records.data(), destination.size())"),
                                   (managed, "MemoryMarshal.AsBytes(records).CopyTo(destination)")):
                    check(body.count("void Write") == body.count(copy) == 1 and "for (" not in body,
                          "expected one shared contiguous batch copy")
                print(f"PASS {name} shared {methods} one whole-span copy per call (C++ and C#)")
            for target in site.writers:
                batch = expected[site.name](target == "spirv")
                for factory in ([False, True] if name == "Mesh" else [False]):
                    tag, cpp, cs_call = calls(name, site, target, batch, factory)
                    cpp_calls.append(cpp)
                    cs_calls.append(cs_call)
                    cases[tag] = batch
    (folder / "Records.g.h").write_text("\n".join(h), encoding="utf8")
    (folder / "Cases.g.inl").write_text("\n".join(cpp_calls), encoding="utf8")
    cs.extend(["internal static partial class Capture { public static void Main() {", *cs_calls, "}}"])
    (folder / "Records.g.cs").write_text("\n".join(cs), encoding="utf8")
    return cases


def execute(binary, folder):
    # Use the same public include set as check_typed_project.check_native.
    entries = json.loads((binary.parent / "compile_commands.json").read_bytes())
    entry = next(e for e in entries if Path(e["file"]) == ROOT / "Test/GPUBackendTester/Main.cpp")
    includes = []
    for flag in re.findall(r'(?:^|\s)[-/]I("[^"]+"|\S+)', entry["command"]):
        path = Path(entry["directory"]) / flag.strip('"')
        if ("header" in path.parts or "_deps" in path.parts
                or (path.parent.name == "codegen" and path.name != "bindings")):
            includes.append("/I" + str(path))
    for file in ("Capture.cpp", "Capture.cs"):
        shutil.copyfile(FIXTURES / file, folder / file)
    shutil.copyfile(FIXTURES / "LegacySceneColor.g.cs", folder / "Legacy.g.cs")
    assembly = escape(str(binary / "Scripting.Managed.dll"))
    (folder / "Writers.csproj").write_text(f"""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <OutputType>Exe</OutputType>
    <TargetFramework>net8.0</TargetFramework>
    <PlatformTarget>x64</PlatformTarget>
    <Nullable>enable</Nullable>
  </PropertyGroup>
  <ItemGroup>
    <Reference Include="Scripting.Managed"><HintPath>{assembly}</HintPath></Reference>
  </ItemGroup>
</Project>
""", encoding="utf8")
    args = ["cl.exe", "/nologo", "/std:c++20", "/EHsc", "/Zc:preprocessor", "/utf-8",
            "/bigobj", "/MD", "/DNOMINMAX=1", "/DUSING_EASTL=0", "/DFMT_SHARED",
            "/O2", "/Gy", "/Gw", *includes, "Capture.cpp", "/link", "/OPT:REF"]
    run_command(args, folder, folder / "msvc.log")
    run_command([folder / "Capture.exe"], folder, folder / "native.log")
    run_command(["dotnet", "build", "Writers.csproj", "-p:Platform=AnyCPU", "--nologo", "-v:q"], folder, folder / "build.log")
    run_command(["dotnet", "bin/Debug/net8.0/Writers.dll"], folder, folder / "managed.log")


def check_transform(tag, batch, payload):
    for i, matrix in enumerate(TRANSFORMS[tag.split("-")[1]]):
        actual = struct.unpack_from("<16f", payload, i*batch.stride)
        v = [2, -3, 5, 1]
        cpu = [sum(v[k]*matrix[k*4+j] for k in range(4)) for j in range(4)]
        shader = [sum(actual[j*4+k]*v[k] for k in range(4)) for j in range(4)]
        check(cpu == shader, f"{tag} [{i}] CPU {cpu} != mul(M,v) {shader}")


def verify(folder, cases):
    for tag, batch in cases.items():
        expected = b"\xa5"*13 + batch.expected + b"\xa5"*17
        (folder / (tag + ".expected")).write_bytes(expected)
        for lang in ("cpp", "cs"):
            path = folder / f"{tag}.{lang}.bin"
            actual = path.read_bytes()
            check(len(actual) == len(expected), f"{path} wrong output length")
            for i, (got, want) in enumerate(zip(actual, expected)):
                if got != want:
                    pos = i - 13
                    field = batch.fields.get(pos, "padding" if 0 <= pos < 2*batch.stride else "guard")
                    raise ValueError(f"{path.name} {field} byte {pos}: {got:02x} expected {want:02x}")
            if tag.startswith("Mesh-"):
                legacy = (folder / (tag.removesuffix("-factory") + ".legacy")).read_bytes()
                check(actual[13:-17] == legacy, f"{path.name} mismatch vs legacy factory")
                check_transform(tag, batch, actual[13:-17])
        print(f"PASS {tag} C++ and C# 2 x {batch.stride} including padding and both guards")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=DEFAULT_BIN)
    parser.add_argument("--results", type=Path, required=True)
    args = parser.parse_args()
    binary, folder = args.bin.resolve(), args.results.resolve()
    folder.mkdir(parents=True, exist_ok=True)
    folder = Path(tempfile.mkdtemp(prefix="capture-", dir=folder))
    print("Shader writer evidence", folder, flush=True)
    cases = generate(binary, folder)
    execute(binary, folder)
    verify(folder, cases)


if __name__ == "__main__":
    main()
