"""Reproducible, equal-work texture payloads for the multi-resource test only."""
import argparse
import ctypes as c
import hashlib
from pathlib import Path
import struct
import zlib

ROOT = Path(__file__).resolve().parents[2]
DEST = ROOT / "tmp" / "async-mesh-textures"
NAMES = [f"plane{i}.png" for i in range(4)]
SIZE = 1024
EXPECTED = 0x37364386


def payload(index):
    # Four repetitions per row give similar compressed sizes across all branches.
    return [hashlib.shake_256(struct.pack(">II", index, y)).digest(SIZE) * 4 for y in range(SIZE)]


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def png(rows):
    header = struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0)
    raw = b"".join(b"\x00" + row for row in rows)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
            chunk(b"IDAT", zlib.compress(raw, 3)) + chunk(b"IEND", b""))


def reference(write):
    mesh = (ROOT / "Test/AsyncMesh/fixtures/triangle.mesh").read_bytes()
    if mesh[:4] != b"CAMH" or struct.unpack_from("<IIIQQ", mesh, 4) != (1, 3, 3, 72, 12):
        raise ValueError("unexpected triangle mesh")
    digest = 2166136261

    def mix(data):
        nonlocal digest
        for value in data:
            digest = ((digest ^ value) * 16777619) & 0xffffffff

    def save(name, data):
        path = DEST / name
        if write:
            path.write_bytes(data)
        if path.read_bytes() != data:
            raise ValueError(f"fixture mismatch: {name}")

    if write:
        DEST.mkdir(parents=True, exist_ok=True)
    mix(mesh[32:])
    for i, name in enumerate(NAMES):
        rows = payload(i)
        save(name, png(rows))
        for row in rows:
            mix(row)
    material = ("mesh=triangle.mesh\ntexture=" + ",".join(NAMES) + "\ntint=FFFFFFFF").encode("ascii")
    save("all.material", material + b"\n")
    save("missing.material", material.replace(b"plane3.png", b"absent.png") + b"\n")
    mix(material)
    print(f"reference {digest:08x}, {len(NAMES)} x {SIZE} x {SIZE} RGBA8")
    if digest != EXPECTED:
        raise ValueError("reference digest mismatch")


def check_dll(path):
    dll = c.CDLL(str(path.resolve()))
    pointer, integer, ns = c.c_void_p, c.c_int, c.c_uint64
    dll.ResourceLoad.restype = pointer
    dll.ResourceLoad.argtypes = [integer, integer, c.POINTER(ns), c.POINTER(ns), c.POINTER(integer)]
    dll.ResourceJoinMany.restype = pointer
    dll.ResourceJoinMany.argtypes = [c.POINTER(pointer), integer, c.POINTER(integer)]
    dll.ResourceRelease.argtypes = [pointer]
    dll.ResourceRelease.restype = None
    dll.ResourceDigest.argtypes = [pointer]
    dll.ResourceDigest.restype = c.c_uint32
    dll.ResourcePlan.argtypes = [integer, c.POINTER(c.c_uint32), integer]

    def require(condition, stage):
        if not condition:
            raise RuntimeError(stage)

    def check_plan(resident):
        marker = 0xfeed
        masks = (c.c_uint32 * 6)(*[marker] * 6)
        require(dll.ResourcePlan(0, masks, 6) == 0 and dll.ResourcePlan(4, None, 6) == 0, "invalid plan inputs")
        for workers in (1, 2, 3, 4, 8):
            jobs = max(1, min(workers, 4 - resident))
            masks[:] = [marker] * 6
            require(dll.ResourcePlan(workers, masks, jobs - 1) == 0 and list(masks) == [marker] * 6,
                    "undersized output changed")
            require(dll.ResourcePlan(workers, masks, 6) == jobs, "wrong number of jobs")
            require(list(masks[jobs:]) == [marker] * (6 - jobs), "plan wrote beyond job count")
            bits = [1 << i for i in (1, 3, 4, 5)]
            expected = [0] * jobs
            expected[0] = 5 + sum(bits[:resident])
            for j, bit in enumerate(bits[resident:]):
                expected[j % jobs] += bit
            require(masks[:jobs] == expected, "job masks differ from independent partition")

    def exercise(resident):
        require(dll.ResourceConfigureTextures(resident) == 1, "set cache")
        check_plan(resident)
        require(dll.ResourceParts() == resident and dll.ResourceCacheHits() == 0, "initial cache")
        inputs = (pointer * 6)()
        bundle = None
        error = integer()
        read, decode = ns(), ns()
        try:
            for i in (1, 3, 0, 5, 4, 2):
                inputs[i] = dll.ResourceLoad(i, 0, c.byref(read), c.byref(decode), c.byref(error))
                require(inputs[i] and not error.value, f"load {i}")
                if i in (1, 3, 4, 5)[:resident]:
                    require(not read.value and not decode.value, "cache hit read from disk")
                require(dll.ResourceConfigureTextures(-1) == 0, "reconfigured with active inputs")
            require(dll.ResourceCacheHits() == resident, "cache hits")
            for wrong in ((0, 3, 2, 1, 4, 5), (0, 1, 2, 3, 4, 4)):
                handles = (pointer * 6)(*(inputs[i] for i in wrong))
                extra = dll.ResourceJoinMany(handles, 6, c.byref(error))
                dll.ResourceRelease(extra)
                require(not extra and error.value == 3, "wrong texture binding was accepted")
            require(not dll.ResourceJoinMany(inputs, 3, c.byref(error)) and error.value == -1, "partial inputs")
            bundle = dll.ResourceJoinMany(inputs, 6, c.byref(error))
            require(bundle and not error.value and dll.ResourceLive() == 1, "join")
        finally:
            for handle in inputs:
                dll.ResourceRelease(handle)
        try:
            require(dll.ResourceConfigureTextures(-1) == 0, "reconfigured with live publication")
            require(dll.ResourceDigest(bundle) == EXPECTED, "digest after part release")
        finally:
            dll.ResourceRelease(bundle)
        require(dll.ResourceParts() == resident and dll.ResourceLive() == 0, "unexpected live resources")
        require(dll.ResourceConfigureTextures(-1) == 1 and dll.ResourceParts() == 0, "cache shutdown")

    require(dll.ResourceConfigureTextures(5) == 0, "invalid cache size")
    require(dll.ResourcePlan(4, (c.c_uint32 * 6)(), 6) == 0, "legacy fixture cannot plan a texture workload")
    for resident in range(5):
        exercise(resident)
    print("validated 0-4 hits, 25 plans, invalid order, duplicate, prefix, active ownership and release")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--generate", action="store_true")
    parser.add_argument("--dll", type=Path)
    args = parser.parse_args()
    reference(args.generate)
    if args.dll:
        check_dll(args.dll)
