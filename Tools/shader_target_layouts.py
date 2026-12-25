"""Independently reconstruct and verify shLib-v4 and its shLib-v3 prefix against the same-SDK v2 assets."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
SCENE = ROOT / "Samples/Mesh3D/CAResources"
TARGETS = (("spirv", "Vulkan"), ("dxil", "D3D12"))
DEFAULT_BIN = ROOT / "out/build/x64-relWithDebugInfo/bin"
TAG = b"CALT0001"
MISSING = 2**64 - 1

# S6 pre-migration capture at f245054, Slang 2026.24.2.
BASELINES = {
    "v1": {
        "Vulkan": "463b7b6cce6cbcd1e59f1f05606fed20501d75ee5512dd5d009776ed78c6ebbf",
        "D3D12": "1e873d8cc1cab2084a72da04831dcfb51a528fe197f783f3fa6fe1b41a52d56e",
    },
    "v2": {
        "Vulkan": "0875a7faef1d2d0b5cf070429b8c6651050851a60af093ee75c4a63dce3b11ad",
        "D3D12": "96d187c2271cd4d7208653b79b476bfa0fe376811d7afcdbc7b9c12167b50ce0",
    },
    "v2mesh": {
        "Vulkan": "700deb685eea191bea90a07644cb97b0bef64779ff661f87241ac285d6f6bacf",
        "D3D12": "cc97094a77ebde190097e64b70fdc590ac153b7c603642f344824ee56de822f3",
    },
}


def check(condition, detail):
    if not condition:
        raise ValueError(detail)


def invoke(binary, *args, success=True):
    proc = subprocess.run([binary, *args], cwd=binary.parent, capture_output=True, timeout=45)
    text = (proc.stdout + proc.stderr).decode("utf8", "replace")
    check((proc.returncode == 0) == success, f"{args} exit={proc.returncode}\n{text[-1800:]}")
    return text


def reflect_document(binary, target, root, shader, path):
    args = ("--reflect", target, root, shader, path)
    invoke(binary, *args)
    raw = path.read_bytes()
    invoke(binary, *args)
    check(raw == path.read_bytes(), f"{shader}: non-deterministic layout")
    for folder in (ROOT, root.resolve(), path.parent.resolve()):
        check(folder.as_posix().encode() not in raw and str(folder).replace("\\", "\\\\").encode() not in raw,
              f"{shader}: machine path in layout")
    doc = json.loads(raw)
    check((doc["version"], doc["target"], doc["module"]) == (1, target, shader), shader)
    encode(LAYOUT, doc["targetLayout"])
    validate(doc["targetLayout"], target, shader)
    return doc


# Fixed public wire schema. List values represent length-prefixed vectors.
OFFSET = dict(category=str, index=int, space=int, count=int, stride=int)
DESCRIPTOR = dict(category=str, set=int, index=int, space=int, slot=int, count=int, type=int)
RANGE = dict(type=int, count=int, set=int, first=int, descriptors=int)
SUBOBJECT = dict(range=int, space=int, offsets=[OFFSET])
NODE = dict(path=str, name=str, kind=str, typeName=str, scalar=str, major=str, resource=str, access=str,
            parent=int, fieldRange=int, rows=int, columns=int, length=int, shape=int, size=int,
            alignment=int, stride=int, elementStride=int, matrixStride=int, offsets=[OFFSET],
            container=[OFFSET], ranges=[RANGE], descriptors=[DESCRIPTOR], subobjects=[SUBOBJECT])
LAYOUT = dict(version=int, target=str, entries=[str], nodes=[NODE])
MODULES = [dict(module=str, layout=LAYOUT)]


class Decoder:
    def __init__(self, data):
        self.data = memoryview(data)

    def take(self, size):
        check(size <= len(self.data), "truncated target layout")
        chunk, self.data = self.data[:size], self.data[size:]
        return chunk

    def read(self, schema):
        if isinstance(schema, dict):
            return {name: self.read(field) for name, field in schema.items()}
        n = int.from_bytes(self.take(8), "little")
        if schema is int:
            return None if n == MISSING else n
        if schema is str:
            return bytes(self.take(n)).decode("utf8")
        check(n <= len(self.data) // 8, "impossible vector size")
        return [self.read(schema[0]) for _ in range(n)]


def encode(schema, value):
    if schema is int:
        check(value is None or (type(value) is int and 0 <= value < MISSING), f"bad number {value}")
        return struct.pack("<Q", MISSING if value is None else value)
    if schema is str:
        raw = value.encode("utf8")
        return struct.pack("<Q", len(raw)) + raw
    if isinstance(schema, list):
        check(type(value) is list, "expected array")
        return struct.pack("<Q", len(value)) + b"".join(encode(schema[0], item) for item in value)
    check(value.keys() == schema.keys(), f"wrong fields {value.keys() ^ schema.keys()}")
    return b"".join(encode(field, value[name]) for name, field in schema.items())


def extension(modules):
    data = encode(MODULES, [dict(module=name, layout=layout) for name, layout in sorted(modules.items())])
    return data + struct.pack("<Q", len(data)) + TAG


def validate(layout, target, module):
    names = layout["entries"]
    check(layout["version"] == 1 and layout["target"] == target and names and len(set(names)) == len(names),
          f"{module}: wrong layout version, target or entries {names}")
    paths = set()
    for i, node in enumerate(layout["nodes"]):
        path = node["path"]
        context = f"{module} {target} {path}"
        check(path and path not in paths and node["kind"], context)
        parent = node["parent"]
        if parent is not None:
            check(0 <= parent < i, f"{context}: invalid parent {parent}")
            origin = layout["nodes"][parent]["path"]
            check(path in (origin + "->", origin + "[]", origin + "[record]", origin + "." + node["name"]),
                  f"{context}: wrong parent {origin}")
        else:
            check(path == node["name"] or any(path.startswith(f"entries.{name}.") for name in names),
                  f"{context}: missing parent")
        for group in ("offsets", "container"):
            keys = [item["category"] for item in node[group]]
            check(len(keys) == len(set(keys)), f"{context}: duplicate {group}")
        positions = {(item["set"], item["index"]) for item in node["descriptors"]}
        check(all(None not in key for key in positions), f"{context}: missing descriptor coordinate")
        check(len(positions) == len(node["descriptors"]), f"{context}: duplicate descriptor")
        for item in node["ranges"]:
            count = item["descriptors"]
            check(count is not None and count <= len(positions), f"{context}: invalid descriptor count")
            check(not count or item["first"] is not None, f"{context}: missing descriptor start")
            for delta in range(count):
                check((item["set"], item["first"] + delta) in positions, f"{context}: dangling descriptor")
        for child in node["subobjects"]:
            check(child["range"] is not None and child["range"] < len(node["ranges"]),
                  f"{context}: dangling subobject")
        paths.add(path)


def membership(payload):
    """Decode CodeGen's little-endian membership side table independently."""
    check(len(payload) >= 32 and payload.endswith(b"CAEU0001"), "missing entry footer")
    start = len(payload) - 16 - int.from_bytes(payload[-16:-8], "little")
    check(start >= 16 and payload[start - 8:start] == TAG, "invalid entry boundary")
    end = start - 16 - int.from_bytes(payload[start - 16:start - 8], "little")
    records, cursor, last = [], start, 0

    def read(fmt):
        nonlocal cursor
        values = struct.unpack_from("<" + fmt, payload, cursor)
        cursor += struct.calcsize("<" + fmt)
        check(cursor <= len(payload) - 16, "entry overrun")
        return values

    def entry():
        here = cursor
        kind, count, length = read("IIQ")
        check((kind == 0 and not count and not length) or
              (kind == 1 and count and length == (count + 31) // 32) or
              (kind == 2 and count and not length), f"invalid entry at {here}")
        check(length <= (len(payload) - cursor) // 4, here)
        words = read(str(length) + "I")
        if words and count % 32:
            check(not words[-1] >> (count % 32), "nonzero tail")
        return here, kind, count, words

    while cursor < len(payload) - 16:
        offset, tag = read("QI")
        check(last <= offset <= end and tag in (1, 2), (last, offset, end, tag))
        if tag == 1:
            values = [entry()]
            last = offset + 4
            check(last <= end and int.from_bytes(payload[offset:last], "little") ==
                  (1 << min(values[0][2], 32)) - 1, "wrong v3 projection")
        else:
            length, = read("Q")
            check(length <= (len(payload) - cursor) // 16, "oversized ranges")
            values = [entry() for _ in range(length)]
            check(all(item[1] for item in values), "absent descriptor")
            last = offset
        records.append((offset, tag, values))
    check(cursor == len(payload) - 16 and records, "incomplete entry table")
    return payload[:start], records


def encode_membership(records):
    block = bytearray()
    for offset, tag, values in records:
        block.extend(struct.pack("<QI", offset, tag))
        if tag == 2:
            block.extend(struct.pack("<Q", len(values)))
        for _, kind, count, words in values:
            block.extend(struct.pack("<IIQ", kind, count, len(words)))
            for word in words:
                block.extend(struct.pack("<I", word))
    return block + struct.pack("<Q", len(block)) + b"CAEU0001"


def decode_library(payload, target):
    if payload.endswith(b"CAEU0001"):
        payload, _ = membership(payload)
    check(len(payload) >= 24 and payload.endswith(TAG), "missing CALT0001")
    size = int.from_bytes(payload[-16:-8], "little")
    start = len(payload) - size - 16
    check(start > 0 and size >= 8, f"invalid layout size {size}")
    reader = Decoder(payload[start:-16])
    modules = {}
    for record in reader.read(MODULES):
        name = record["module"]
        check(name.endswith(".slang") and "\\" not in name and ":" not in name and
              not set(name.split("/")).intersection(("", ".", "..")) and name not in modules,
              f"invalid or duplicate module {name}")
        validate(record["layout"], target, name)
        modules[name] = record["layout"]
    check(modules and not reader.data, "empty or trailing target layouts")
    return payload[:start], modules


def artifact(assets, backend, version=4):
    filename = backend + "ShaderLibrary.shLib"
    library = assets / filename
    manifest = assets.with_name(assets.name + ".shader-manifests") / (filename + ".manifest")
    payload = library.read_bytes()
    metadata = manifest.read_bytes()
    digest = hashlib.sha256(payload).hexdigest()
    check(payload and metadata.decode("ascii").splitlines() == [f"shLib-v{version}", backend.lower(), digest],
          f"invalid library or manifest {manifest}")
    return payload, metadata


def check_scene_nodes(layout, major="row"):
    nodes = {node["path"]: node for node in layout["nodes"]}
    check(set(layout["entries"]) == {"vertex:vert", "fragment:frag"}, layout["entries"])
    for field, size, member, order in (("camera", 64, "viewProjMatrix", "row"), ("objectData", 80, "model", major)):
        path = "sceneParams->." + field
        buffer = nodes[path]
        record = nodes[path + "[record]"]
        matrix = nodes[path + "[record]." + member]
        check((buffer["resource"], buffer["access"], buffer["elementStride"], record["size"]) ==
              ("structuredBuffer", "read", size, size), path)
        check((matrix["rows"], matrix["columns"], matrix["major"], matrix["matrixStride"]) ==
              (4, 4, order, 16), matrix)


def prepare(root, binary):
    """Stage the immutable fixtures and compile fresh products for both mount tests."""
    legacy = ROOT / "Test/ShaderParameters/Legacy"
    for _, backend in TARGETS:
        for folder in ("v1", "v2", "v2mesh"):
            source = legacy / folder / "assets"
            payload, _ = artifact(source, backend, 1 if folder == "v1" else 2)
            check(hashlib.sha256(payload).hexdigest() == BASELINES[folder][backend], f"wrong {folder} {backend}")
            for parent in (source, source.with_name("assets.shader-manifests")):
                name = backend + "ShaderLibrary.shLib" + ("" if parent == source else ".manifest")
                dest = root / folder / parent.name / name
                dest.parent.mkdir(parents=True, exist_ok=True)
                if dest.exists():
                    check(dest.read_bytes().splitlines() == (parent / name).read_bytes().splitlines()
                          if parent != source else dest.read_bytes() == payload, f"unexpected existing {dest}")
                else:
                    shutil.copyfile(parent / name, dest)
        for folder, content in (("v3", ROOT / "CAResources"), ("v3mesh", SCENE)):
            assets = root / folder.replace("v3", "v4") / "assets"
            invoke(binary, binary.parent / (backend + "RenderBackend.dll"), content, assets)
            payload, _ = artifact(assets, backend)
            prefix, _ = membership(payload)
            # Keep genuine old-reader fixtures separate from the full current library.
            filename = backend + "ShaderLibrary.shLib"
            file = root / folder / "assets" / filename
            meta = root / folder / "assets.shader-manifests" / (filename + ".manifest")
            file.parent.mkdir(parents=True, exist_ok=True)
            meta.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(prefix)
            meta.write_text(f"shLib-v3\n{backend.lower()}\n{hashlib.sha256(prefix).hexdigest()}\n", encoding="ascii")


def verify_baselines(root, binary):
    with tempfile.TemporaryDirectory(prefix="shader migration ") as folder:
        output = Path(folder) / "reflection.json"
        for suffix, content, expected in (("", ROOT / "CAResources", 15), ("mesh", SCENE, 2)):
            names = sorted(p.relative_to(content).as_posix() for p in content.rglob("*.slang"))
            check(len(names) == expected, f"unexpected module set {names}")
            for target, backend in TARGETS:
                old, _ = artifact(root / ("v2" + suffix) / "assets", backend, 2)
                check(hashlib.sha256(old).hexdigest() == BASELINES["v2" + suffix][backend],
                      f"{backend} {content}: unexpected v2 baseline")
                payload, _ = artifact(root / ("v3" + suffix) / "assets", backend, 3)
                current, _ = artifact(root / ("v4" + suffix) / "assets", backend)
                historical, records = membership(current)
                check(historical == payload, f"{backend}: v3 prefix mismatch")
                check(sum(tag == 2 for _, tag, _ in records) == expected, "missing module memberships")
                prefix, modules = decode_library(payload, target)
                check(prefix == old, f"{backend} {content}: v2 tables or programs changed")
                check(sorted(modules) == names, f"{backend} {content}: wrong module set {list(modules)}")
                reflected = {}
                for name in names:
                    entries = {"TestComputeShader.slang": {"compute:testGenerator0"},
                               "TestComputeVertexBuffer.slang": {"compute:computeMain"}}
                    expected_entries = entries.get(Path(name).name, {"vertex:vert", "fragment:frag"})
                    check(set(modules[name]["entries"]) == expected_entries and modules[name]["nodes"],
                          f"{backend} {name}: missing nodes or unexpected entries {modules[name]['entries']}")
                    doc = reflect_document(binary, target, content, name, output)
                    reflected[name] = doc["targetLayout"]
                    check(modules[name] == reflected[name], f"{backend} {name}: layout mismatch")
                    if suffix == "mesh":
                        check_scene_nodes(modules[name])
                rebuilt = old + extension(reflected)
                check(payload == rebuilt, f"{backend} {content}: reconstruction mismatch")
                check(current == rebuilt + encode_membership(records), f"{backend}: invalid v4 reconstruction")
                print(backend, content, "v4 sha256=" + hashlib.sha256(current).hexdigest(), "records=", len(records))
                print(backend, content, f"modules={len(names)} v2={len(old)} v3={len(rebuilt)}",
                      "reconstructed sha256=" + hashlib.sha256(rebuilt).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT / "out/s6")
    parser.add_argument("--bin", type=Path, default=DEFAULT_BIN)
    parser.add_argument("--prepare", action="store_true", help="Stage historical libraries and compile fresh v4 assets and stage their v3 prefixes")
    args = parser.parse_args()
    binary = args.bin.resolve() / "ShaderLibraryCompiler.exe"
    if args.prepare:
        prepare(args.root.resolve(), binary)
    verify_baselines(args.root.resolve(), binary)
