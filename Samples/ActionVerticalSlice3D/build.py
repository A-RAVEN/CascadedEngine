#!/usr/bin/env python3
"""Project-side deterministic build script for Samples/ActionVerticalSlice3D.

Steps:
  1. Deterministically generate all source assets under CAResources/ (Hero.glb with 9 joints and
     6 animation clips, ArenaFloor/Ramp/Pillar/UnusedProp static GLBs with real normals/UV/tangents,
     PNG textures, WAV audio).
  2. Build Scripting/Game/Cascaded.Game.csproj -> out/samples/ActionVerticalSlice3D/GameScripts.dll
     (+ sibling Cascaded.*.dll so the real C# importer discovers Packages/Audio) and copy the
     Jolt/Audio/RuntimeUI native DLLs beside it.
  3. Run the real engine import pipeline (CascadedEditor.exe --project <dir> --import-artifacts)
     which compiles .glb/.png/.wav into CAAssets/ (.mesh v2/.skel/.anim/.tex/.aud + AssetArtifacts.json).
  4. Author structured runtime assets from the manifest GUIDs/product paths: PbrMaterial .mat files,
     AnimMontage .montage files, Audio cues (.cue), RuntimeUI Hud.rml/Hud.rcss and Scenes/Arena.scene.
  5. Compile Vulkan + D3D12 project ShaderLibraries (CAAssets/*.shLib + manifests).
"""
import argparse
import json
import math
import shutil
import struct
import subprocess
import sys
import uuid
import zlib
from pathlib import Path

SAMPLE_DIR = Path(__file__).resolve().parent
REPO_ROOT = SAMPLE_DIR.parents[1]
GUID_NS = uuid.UUID("6f3f9d0e-2c4a-4f5a-9a55-0a11ce0d3a01")


def guid_for(name: str) -> str:
    return str(uuid.uuid5(GUID_NS, name))


def run(cmd, cwd=None):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    result = subprocess.run(cmd, cwd=cwd)
    if result.returncode != 0:
        raise SystemExit(result.returncode)
    return result


# --------------------------------------------------------------------------------------
# Deterministic source asset writers (PNG / WAV / glTF 2.0 binary .glb)
# --------------------------------------------------------------------------------------

def write_png(path: Path, width: int, height: int, rgba: bytes) -> None:
    assert len(rgba) == width * height * 4
    raw = b"".join(b"\x00" + rgba[y * width * 4:(y + 1) * width * 4] for y in range(height))

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(raw, 9))
           + chunk(b"IEND", b""))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


def solid_texture(width: int, height: int, fn) -> bytes:
    out = bytearray(width * height * 4)
    for y in range(height):
        for x in range(width):
            r, g, b, a = fn(x, y)
            off = (y * width + x) * 4
            out[off:off + 4] = bytes((r & 255, g & 255, b & 255, a & 255))
    return bytes(out)


def write_wav(path: Path, samples: list[float], rate: int = 48000) -> None:
    data = bytearray()
    for s in samples:
        v = max(-1.0, min(1.0, s))
        data.extend(struct.pack("<h", int(round(v * 32767.0))))
    riff_size = 36 + len(data)
    header = b"RIFF" + struct.pack("<I", riff_size) + b"WAVE"
    fmt = b"fmt " + struct.pack("<IHHIIHH", 16, 1, 1, rate, rate * 2, 2, 16)
    chunk = b"data" + struct.pack("<I", len(data)) + bytes(data)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(header + fmt + chunk)


def make_tone_samples(duration: float, fn, rate: int = 48000) -> list[float]:
    n = int(duration * rate)
    return [fn(i / rate, i / n) for i in range(n)]


def lcg(seed: int):
    state = seed & 0xFFFFFFFF
    while True:
        state = (1664525 * state + 1013904223) & 0xFFFFFFFF
        yield (state / 0x7FFFFFFF) - 1.0


# std::hash<Quaternion> order: System.Numerics row-vector composition q = qa * qb applies qa then qb.
def q_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (
        aw * bx + ax * bw + ay * bz - az * by,
        aw * by - ax * bz + ay * bw + az * bx,
        aw * bz + ax * by - ay * bx + az * bw,
        aw * bw - ax * bx - ay * by - az * bz,
    )


def qx(angle: float):
    return (math.sin(angle * 0.5), 0.0, 0.0, math.cos(angle * 0.5))


def qy(angle: float):
    return (0.0, math.sin(angle * 0.5), 0.0, math.cos(angle * 0.5))


def qz(angle: float):
    return (0.0, 0.0, math.sin(angle * 0.5), math.cos(angle * 0.5))


class GlbBuilder:
    def __init__(self):
        self.buf = bytearray()
        self.views = []
        self.accessors = []

    def _align(self):
        while len(self.buf) % 4 != 0:
            self.buf.append(0)

    def add_view(self, data: bytes, target: int | None = None) -> int:
        self._align()
        off = len(self.buf)
        self.buf.extend(data)
        view = {"buffer": 0, "byteOffset": off, "byteLength": len(data)}
        if target is not None:
            view["target"] = target
        self.views.append(view)
        return len(self.views) - 1

    def add_accessor(self, values, fmt: str, component: int, kind: str, count: int,
                     target: int | None = None, minmax: bool = False, normalized: bool = False) -> int:
        view = self.add_view(struct.pack(fmt, *values), target)
        acc = {"bufferView": view, "componentType": component, "count": count, "type": kind}
        if normalized:
            acc["normalized"] = True
        if minmax:
            if kind == "VEC3":
                xs = values[0::3]
                ys = values[1::3]
                zs = values[2::3]
                acc["min"] = [min(xs), min(ys), min(zs)]
                acc["max"] = [max(xs), max(ys), max(zs)]
            elif kind == "SCALAR":
                acc["min"] = [min(values)]
                acc["max"] = [max(values)]
        self.accessors.append(acc)
        return len(self.accessors) - 1

    def to_glb(self, gltf: dict) -> bytes:
        self._align()
        gltf["buffers"] = [{"byteLength": len(self.buf)}]
        gltf["bufferViews"] = self.views
        gltf["accessors"] = self.accessors
        jbytes = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
        while len(jbytes) % 4 != 0:
            jbytes += b" "
        total = 12 + 8 + len(jbytes) + 8 + len(self.buf)
        return (struct.pack("<III", 0x46546C67, 2, total)
                + struct.pack("<II", len(jbytes), 0x4E4F534A) + jbytes
                + struct.pack("<II", len(self.buf), 0x004E4942) + bytes(self.buf))


def box_faces(center, half):
    cx, cy, cz = center
    hx, hy, hz = half
    faces = [
        ((1, 0, 0), (0, 0, -1), (0, 1, 0), hx, hy, hz),
        ((-1, 0, 0), (0, 0, 1), (0, 1, 0), hx, hy, hz),
        ((0, 1, 0), (1, 0, 0), (0, 0, -1), hx, hy, hz),
        ((0, -1, 0), (1, 0, 0), (0, 0, 1), hx, hy, hz),
        ((0, 0, 1), (1, 0, 0), (0, 1, 0), hx, hy, hz),
        ((0, 0, -1), (-1, 0, 0), (0, 1, 0), hx, hy, hz),
    ]
    positions = []
    normals = []
    uvs = []
    tangents = []
    indices = []
    base = 0
    for n, t, b, ex, ey, ez in faces:
        if t[0]:
            he_t, he_b = ex, (ey if b[1] else ez)
        elif t[1]:
            he_t, he_b = ey, (ex if b[0] else ez)
        else:
            he_t, he_b = ez, (ex if b[0] else ey)
        nvec = n
        for su, sv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            p = (
                cx + n[0] * (ex if n[0] else 0) + t[0] * su * he_t + b[0] * sv * he_b,
                cy + n[1] * (ey if n[1] else 0) + t[1] * su * he_t + b[1] * sv * he_b,
                cz + n[2] * (ez if n[2] else 0) + t[2] * su * he_t + b[2] * sv * he_b,
            )
            positions.extend(p)
            normals.extend(nvec)
            uvs.extend((0.0 if su < 0 else 1.0, 0.0 if sv < 0 else 1.0))
            tangents.extend((t[0], t[1], t[2], 1.0))
        indices.extend((base, base + 1, base + 2, base, base + 2, base + 3))
        base += 4
    return positions, normals, uvs, tangents, indices


def build_static_box_glb(name: str, center, half) -> bytes:
    pos, nrm, uv, tan, idx = box_faces(center, half)
    g = GlbBuilder()
    p_acc = g.add_accessor(pos, f"<{len(pos)}f", 5126, "VEC3", len(pos) // 3, target=34962, minmax=True)
    n_acc = g.add_accessor(nrm, f"<{len(nrm)}f", 5126, "VEC3", len(nrm) // 3, target=34962)
    t_uv = g.add_accessor(uv, f"<{len(uv)}f", 5126, "VEC2", len(uv) // 2, target=34962)
    t_acc = g.add_accessor(tan, f"<{len(tan)}f", 5126, "VEC4", len(tan) // 4, target=34962)
    i_acc = g.add_accessor(idx, f"<{len(idx)}I", 5125, "SCALAR", len(idx), target=34963)
    gltf = {
        "asset": {"version": "2.0", "generator": "ActionVerticalSlice3D build.py"},
        "scene": 0,
        "scenes": [{"nodes": [0]}],
        "nodes": [{"name": name, "mesh": 0}],
        "meshes": [{"name": name, "primitives": [{
            "attributes": {"POSITION": p_acc, "NORMAL": n_acc, "TEXCOORD_0": t_uv, "TANGENT": t_acc},
            "indices": i_acc,
        }]}],
    }
    return g.to_glb(gltf)


HERO_JOINTS = [
    ("Root", None, (0.0, 0.10, 0.0)),
    ("Spine", 0, (0.0, 0.32, 0.0)),
    ("Head", 1, (0.0, 0.33, 0.0)),
    ("LeftUpperLeg", 0, (-0.14, -0.06, 0.0)),
    ("LeftLowerLeg", 3, (0.0, -0.40, 0.0)),
    ("LeftFoot", 4, (0.0, -0.42, 0.0)),
    ("RightUpperLeg", 0, (0.14, -0.06, 0.0)),
    ("RightLowerLeg", 6, (0.0, -0.40, 0.0)),
    ("RightFoot", 7, (0.0, -0.42, 0.0)),
]

HERO_PARTS = [
    # (center, half, jointIndex)
    ((0.0, 0.28, 0.0), (0.21, 0.26, 0.12), 1),     # Torso
    ((0.0, 0.75, 0.0), (0.13, 0.13, 0.13), 2),     # Head
    ((0.0, 0.08, 0.0), (0.18, 0.09, 0.11), 0),     # Pelvis
    ((-0.14, -0.16, 0.0), (0.08, 0.20, 0.09), 3),  # Left upper leg
    ((-0.14, -0.57, 0.0), (0.07, 0.21, 0.08), 4),  # Left lower leg
    ((-0.14, -0.82, -0.04), (0.075, 0.035, 0.14), 5),  # Left foot
    ((0.14, -0.16, 0.0), (0.08, 0.20, 0.09), 6),   # Right upper leg
    ((0.14, -0.57, 0.0), (0.07, 0.21, 0.08), 7),   # Right lower leg
    ((0.14, -0.82, -0.04), (0.075, 0.035, 0.14), 8),   # Right foot
    ((-0.30, 0.30, 0.0), (0.06, 0.22, 0.07), 1),   # Left arm (spine)
    ((0.30, 0.30, 0.0), (0.06, 0.22, 0.07), 1),    # Right arm (spine)
    ((0.42, 0.24, -0.42), (0.03, 0.03, 0.45), 1),  # Blade (spine) — makes AttackLight swing visible
]


def build_hero_glb() -> bytes:
    g = GlbBuilder()
    pos, nrm, uv, tan, idx = [], [], [], [], []
    joints, weights = [], []
    base = 0
    for center, half, joint in HERO_PARTS:
        p, n, u, t, i = box_faces(center, half)
        pos.extend(p)
        nrm.extend(n)
        uv.extend(u)
        tan.extend(t)
        idx.extend(base + k for k in i)
        vertex_count = len(p) // 3
        for _ in range(vertex_count):
            joints.extend((joint, 0, 0, 0))
            weights.extend((1.0, 0.0, 0.0, 0.0))
        base += vertex_count

    n_verts = len(pos) // 3
    p_acc = g.add_accessor(pos, f"<{len(pos)}f", 5126, "VEC3", n_verts, target=34962, minmax=True)
    n_acc = g.add_accessor(nrm, f"<{len(nrm)}f", 5126, "VEC3", n_verts, target=34962)
    uv_acc = g.add_accessor(uv, f"<{len(uv)}f", 5126, "VEC2", n_verts, target=34962)
    tan_acc = g.add_accessor(tan, f"<{len(tan)}f", 5126, "VEC4", n_verts, target=34962)
    j_acc = g.add_accessor(joints, f"<{len(joints)}H", 5123, "VEC4", n_verts, target=34962)
    w_acc = g.add_accessor(weights, f"<{len(weights)}f", 5126, "VEC4", n_verts, target=34962)
    i_acc = g.add_accessor(idx, f"<{len(idx)}I", 5125, "SCALAR", len(idx), target=34963)

    # Bind-pose world translations -> inverse bind matrices (glTF column-major 16 floats, translation in last column).
    bind_world = {}
    for j, (_, parent, trans) in enumerate(HERO_JOINTS):
        px, py, pz = trans if parent is None else (
            trans[0] + bind_world[parent][0], trans[1] + bind_world[parent][1], trans[2] + bind_world[parent][2])
        bind_world[j] = (px, py, pz)
    ibm = []
    for j in range(len(HERO_JOINTS)):
        x, y, z = bind_world[j]
        ibm.extend((1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -x, -y, -z, 1))
    ibm_acc = g.add_accessor(ibm, f"<{len(ibm)}f", 5126, "MAT4", len(HERO_JOINTS))

    def add_anim(name, channels):
        """channels: list of (nodeIndex, path, times, values) with values tuples."""
        samplers = []
        gltf_channels = []
        for node, path, times, values in channels:
            in_acc = g.add_accessor(times, f"<{len(times)}f", 5126, "SCALAR", len(times), minmax=True)
            flat = [c for v in values for c in v]
            kind = {"translation": "VEC3", "scale": "VEC3", "rotation": "VEC4"}[path]
            ncomp = 3 if kind == "VEC3" else 4
            out_acc = g.add_accessor(flat, f"<{len(flat)}f", 5126, kind, len(values) * 1)
            samplers.append({"input": in_acc, "output": out_acc, "interpolation": "LINEAR"})
            gltf_channels.append({"sampler": len(samplers) - 1, "target": {"node": node, "path": path}})
        return {"name": name, "samplers": samplers, "channels": gltf_channels}

    def rot_track(node, times, angles, axis):
        q = qx if axis == "x" else (qy if axis == "y" else qz)
        return (node, "rotation", times, [q(a) for a in angles])

    def trans_track(node, times, vecs):
        return (node, "translation", times, [tuple(v) for v in vecs])

    def root_trans(times, ys):
        return trans_track(0, times, [(0.0, y, 0.0) for y in ys])

    animations = []
    # Idle (2.0s loop)
    t_idle = [0.0, 0.5, 1.0, 1.5, 2.0]
    animations.append(add_anim("Idle", [
        root_trans(t_idle, [0.10, 0.085, 0.10, 0.115, 0.10]),
        rot_track(1, t_idle, [0.02, 0.06, 0.02, -0.02, 0.02], "x"),
        rot_track(2, t_idle, [0.0, 0.04, 0.0, -0.03, 0.0], "x"),
    ]))
    # Walk (1.0s loop) — foot contacts at 0.25 (Left) / 0.75 (Right)
    t_walk = [0.0, 0.25, 0.5, 0.75, 1.0]
    animations.append(add_anim("Walk", [
        root_trans(t_walk, [0.09, 0.10, 0.09, 0.10, 0.09]),
        rot_track(1, t_walk, [0.06, 0.08, 0.06, 0.08, 0.06], "x"),
        rot_track(3, t_walk, [0.5, 0.0, -0.5, 0.0, 0.5], "x"),
        rot_track(4, t_walk, [-0.1, -0.35, -0.1, -0.25, -0.1], "x"),
        rot_track(5, t_walk, [0.08, 0.0, -0.06, 0.0, 0.08], "x"),
        rot_track(6, t_walk, [-0.5, 0.0, 0.5, 0.0, -0.5], "x"),
        rot_track(7, t_walk, [-0.1, -0.25, -0.1, -0.35, -0.1], "x"),
        rot_track(8, t_walk, [-0.06, 0.0, 0.08, 0.0, -0.06], "x"),
    ]))
    # Run (0.6s loop) — foot contacts at 0.15 (Left) / 0.45 (Right)
    t_run = [0.0, 0.15, 0.30, 0.45, 0.60]
    animations.append(add_anim("Run", [
        root_trans(t_run, [0.07, 0.11, 0.07, 0.11, 0.07]),
        rot_track(1, t_run, [0.24, 0.2, 0.24, 0.2, 0.24], "x"),
        rot_track(2, t_run, [-0.12, -0.1, -0.12, -0.1, -0.12], "x"),
        rot_track(3, t_run, [0.9, 0.1, -0.8, 0.0, 0.9], "x"),
        rot_track(4, t_run, [-0.2, -0.9, -0.25, -0.6, -0.2], "x"),
        rot_track(5, t_run, [0.1, -0.1, 0.1, 0.0, 0.1], "x"),
        rot_track(6, t_run, [-0.8, 0.0, 0.9, 0.1, -0.8], "x"),
        rot_track(7, t_run, [-0.25, -0.6, -0.2, -0.9, -0.25], "x"),
        rot_track(8, t_run, [0.1, 0.0, 0.1, -0.1, 0.1], "x"),
    ]))
    # Jump (0.8s non-loop)
    t_jump = [0.0, 0.12, 0.30, 0.55, 0.80]
    animations.append(add_anim("Jump", [
        root_trans(t_jump, [0.10, 0.00, 0.16, 0.08, 0.10]),
        rot_track(1, t_jump, [0.0, 0.32, 0.16, 0.2, 0.0], "x"),
        rot_track(3, t_jump, [0.0, 0.5, 0.7, 0.2, 0.0], "x"),
        rot_track(4, t_jump, [0.0, -0.9, -1.1, -0.4, 0.0], "x"),
        rot_track(6, t_jump, [0.0, 0.5, 0.7, 0.2, 0.0], "x"),
        rot_track(7, t_jump, [0.0, -0.9, -1.1, -0.4, 0.0], "x"),
    ]))
    # AttackLight (0.6s non-loop) — wind-up then slash across [0.12, 0.35] hitbox window.
    t_atk = [0.0, 0.12, 0.20, 0.35, 0.45, 0.60]
    yaw = [0.0, -0.55, -0.30, 0.55, 0.35, 0.05]
    pitch = [0.05, 0.10, 0.15, 0.25, 0.15, 0.05]
    spine_rot = [q_mul(qy(a), qx(b)) for a, b in zip(yaw, pitch)]
    animations.append(add_anim("AttackLight", [
        root_trans(t_atk, [0.10, 0.07, 0.06, 0.07, 0.08, 0.10]),
        (1, "rotation", t_atk, spine_rot),
        rot_track(2, t_atk, [0.0, -0.25, -0.15, 0.25, 0.15, 0.0], "y"),
        rot_track(3, t_atk, [0.0, 0.15, 0.2, 0.15, 0.1, 0.0], "x"),
        rot_track(6, t_atk, [0.0, -0.1, -0.15, -0.1, -0.05, 0.0], "x"),
    ]))
    # Dodge (0.45s non-loop) — crouch roll with rapid displacement posture.
    t_dodge = [0.0, 0.10, 0.22, 0.35, 0.45]
    animations.append(add_anim("Dodge", [
        trans_track(0, t_dodge, [(0.0, 0.10, 0.0), (0.0, 0.02, 0.04), (0.0, -0.02, 0.08), (0.0, 0.04, 0.04), (0.0, 0.10, 0.0)]),
        rot_track(1, t_dodge, [0.0, 0.6, 1.0, 0.5, 0.05], "x"),
        rot_track(2, t_dodge, [0.0, 0.2, 0.3, 0.15, 0.0], "x"),
        rot_track(3, t_dodge, [0.0, 0.5, 0.8, 0.4, 0.0], "x"),
        rot_track(4, t_dodge, [0.0, -0.8, -1.2, -0.7, 0.0], "x"),
        rot_track(6, t_dodge, [0.0, 0.5, 0.8, 0.4, 0.0], "x"),
        rot_track(7, t_dodge, [0.0, -0.8, -1.2, -0.7, 0.0], "x"),
    ]))

    children = {i: [] for i in range(len(HERO_JOINTS))}
    nodes = []
    for i, (name, parent, trans) in enumerate(HERO_JOINTS):
        node = {"name": name, "translation": list(trans)}
        if parent is not None:
            children[parent].append(i)
        nodes.append(node)
    for i, kids in children.items():
        if kids:
            nodes[i]["children"] = kids
    nodes.append({"name": "HeroMesh", "mesh": 0, "skin": 0})

    skel_root = 0  # Root index
    gltf = {
        "asset": {"version": "2.0", "generator": "ActionVerticalSlice3D build.py"},
        "scene": 0,
        "scenes": [{"nodes": [0, len(nodes) - 1]}],
        "nodes": nodes,
        "meshes": [{"name": "HeroMesh", "primitives": [{
            "attributes": {
                "POSITION": p_acc, "NORMAL": n_acc, "TEXCOORD_0": uv_acc, "TANGENT": tan_acc,
                "JOINTS_0": j_acc, "WEIGHTS_0": w_acc,
            },
            "indices": i_acc,
        }]}],
        "skins": [{
            "name": "HeroRig",
            "joints": list(range(len(HERO_JOINTS))),
            "inverseBindMatrices": ibm_acc,
            "skeleton": skel_root,
        }],
        "animations": animations,
    }
    return g.to_glb(gltf)


def generate_sources(sample_dir: Path) -> None:
    res = sample_dir / "CAResources"
    models = res / "Models"
    tex = res / "Textures"
    audio = res / "Audio"
    for d in (models, tex, audio):
        d.mkdir(parents=True, exist_ok=True)

    # Models
    (models / "Hero.glb").write_bytes(build_hero_glb())
    (models / "ArenaFloor.glb").write_bytes(build_static_box_glb("ArenaFloor", (0.0, -0.25, 0.0), (12.0, 0.25, 12.0)))
    (models / "Ramp.glb").write_bytes(build_static_box_glb("Ramp", (0.0, 0.0, 0.0), (1.6, 0.1, 3.5)))
    (models / "Pillar.glb").write_bytes(build_static_box_glb("Pillar", (0.0, 0.0, 0.0), (0.5, 1.25, 0.5)))
    (models / "UnusedProp.glb").write_bytes(build_static_box_glb("UnusedProp", (0.0, 0.0, 0.0), (0.5, 0.5, 0.5)))

    # Textures (base colour / tangent-space normal / metallic-roughness G=rough B=metal)
    write_png(tex / "ArenaFloorBase.png", 64, 64, solid_texture(64, 64, lambda x, y: (
        92 + ((x // 16 + y // 16) % 2) * 26, 108 + ((x // 16 + y // 16) % 2) * 26, 128 + ((x // 16 + y // 16) % 2) * 22, 255)))
    write_png(tex / "ArenaFloorNormal.png", 16, 16, bytes((128, 128, 255, 255)) * 256)
    write_png(tex / "ArenaFloorMR.png", 16, 16, bytes((0, 225, 8, 255)) * 256)

    write_png(tex / "RampBase.png", 64, 64, solid_texture(64, 64, lambda x, y: (
        (214, 150, 62) if (y // 8) % 2 == 0 else (74, 82, 96)) + (255,)))
    write_png(tex / "RampNormal.png", 16, 16, bytes((128, 140, 250, 255)) * 256)
    write_png(tex / "RampMR.png", 16, 16, bytes((0, 170, 18, 255)) * 256)

    write_png(tex / "PillarBase.png", 64, 64, solid_texture(64, 64, lambda x, y: (
        170, 88, 96, 255) if (y // 10) % 2 == 0 else (128, 64, 72, 255)))
    write_png(tex / "PillarNormal.png", 16, 16, bytes((128, 128, 255, 255)) * 256)
    write_png(tex / "PillarMR.png", 16, 16, bytes((0, 190, 30, 255)) * 256)

    write_png(tex / "HeroBase.png", 64, 64, solid_texture(64, 64, lambda x, y: (
        (66, 140, 236, 255) if y < 40 else ((240, 196, 72, 255) if ((x // 8) + (y // 8)) % 2 == 0 else (196, 150, 48, 255)))))
    write_png(tex / "HeroNormal.png", 16, 16, bytes((128, 128, 255, 255)) * 256)
    write_png(tex / "HeroMR.png", 16, 16, bytes((0, 130, 70, 255)) * 256)

    # Audio (deterministic PCM)
    noise = lcg(20270101)
    write_wav(audio / "Footstep.wav", make_tone_samples(0.09, lambda t, u: (
        (math.sin(2 * math.pi * 105 * t) * 0.7 + next(noise) * 0.3) * (1.0 - u) ** 2 * 0.8)))
    noise = lcg(20270102)
    write_wav(audio / "AttackSwing.wav", make_tone_samples(0.18, lambda t, u: (
        (next(noise) * 0.7 + math.sin(2 * math.pi * (420 + 260 * u) * t) * 0.4) * math.sin(math.pi * u) * 0.8)))
    noise = lcg(20270103)
    write_wav(audio / "Dodge.wav", make_tone_samples(0.14, lambda t, u: (
        (math.sin(2 * math.pi * (320 - 180 * u) * t) * 0.6 + next(noise) * 0.4) * math.sin(math.pi * u) * 0.8)))
    write_wav(audio / "UnusedSfx.wav", make_tone_samples(0.10, lambda t, u: math.sin(2 * math.pi * 440 * t) * 0.5 * (1.0 - u)))


# --------------------------------------------------------------------------------------
# Engine-toolchain helpers
# --------------------------------------------------------------------------------------

def ensure_native_dll(candidates: list[Path], cfg_cmd: list[str], build_cmd: list[str], label: str) -> Path:
    for c in candidates:
        if c.is_file():
            return c
    run(cfg_cmd, cwd=REPO_ROOT)
    run(build_cmd, cwd=REPO_ROOT)
    for c in candidates:
        if c.is_file():
            return c
    raise SystemExit(f"ERROR: {label} not found in {[str(c) for c in candidates]}")


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")


def write_json(path: Path, doc) -> None:
    write_text(path, json.dumps(doc, indent=2, ensure_ascii=False) + "\n")


def write_material(path: Path, guid: str, base_color, metallic: float, roughness: float,
                   cast_shadows: bool, receive_shadows: bool, base_texture=None,
                   normal_texture=None, metallic_roughness_texture=None) -> None:
    data = {
        "BaseColorFactor": base_color,
        "MetallicFactor": metallic,
        "RoughnessFactor": roughness,
        "AlphaCutoff": 0.0,
        "DoubleSided": False,
        "CastShadows": cast_shadows,
        "ReceiveShadows": receive_shadows,
        "BaseColorTexture": base_texture,
        "NormalTexture": normal_texture,
        "MetallicRoughnessTexture": metallic_roughness_texture,
    }
    write_json(path, {"type": "cascaded.rendering.pbr", "version": 1, "assetGuid": guid, "data": data})


def write_cue(path: Path, guid: str, clips: list[str], volume: float, cooldown: float) -> None:
    write_json(path, {
        "assetGuid": guid,
        "type": "audio.sound-cue",
        "version": 1,
        "data": {
            "Clips": clips,
            "Bus": 2,
            "Volume": volume,
            "VolumeJitter": 0.0,
            "Pitch": 1.0,
            "PitchJitter": 0.0,
            "Loop": False,
            "Spatial": True,
            "AllowVirtualize": True,
            "MinDistance": 6.0,
            "MaxDistance": 35.0,
            "Attenuation": 0,
            "Priority": 6,
            "CooldownSeconds": cooldown,
            "MaxInstances": 4,
            "ReverbSend": 0.1,
        },
    })


def write_authored_assets(sample_dir: Path, entries: list[dict]) -> dict:
    ca = sample_dir / "CAAssets"

    def product(source_rel: str, suffix: str) -> dict:
        matches = [e for e in entries
                   if e.get("sourcePath") == source_rel and str(e.get("productPath", "")).lower().endswith(suffix.lower())]
        if not matches:
            raise SystemExit(f"ERROR: manifest has no {suffix} product for {source_rel}; entries for source: "
                             + str([(e.get("sourcePath"), e.get("productPath"), e.get("subAssetKey")) for e in entries]))
        return matches[0]

    hero_mesh = product("Models/Hero.glb", ".mesh")
    hero_skel = product("Models/Hero.glb", "Skeleton.skel")
    anims = {}
    for clip in ("Idle", "Walk", "Run", "Jump", "AttackLight", "Dodge"):
        key = f"anim:{clip}"
        found = [e for e in entries if e.get("sourcePath") == "Models/Hero.glb" and e.get("subAssetKey") == key]
        if not found:
            raise SystemExit(f"ERROR: manifest missing {key} for Models/Hero.glb")
        anims[clip] = found[0]
    floor_mesh = product("Models/ArenaFloor.glb", ".mesh")
    ramp_mesh = product("Models/Ramp.glb", ".mesh")
    pillar_mesh = product("Models/Pillar.glb", ".mesh")
    unused_mesh = product("Models/UnusedProp.glb", ".mesh")

    def tex(name: str) -> dict:
        e = product(f"Textures/{name}.png", ".tex")
        return {"guid": e["assetGuid"], "path": e["productPath"]}

    def aud(name: str) -> str:
        return product(f"Audio/{name}.wav", ".aud")["productPath"]

    # Materials (.mat, never in AssetArtifacts.json)
    mats = ca / "Materials"
    write_material(mats / "ArenaFloor.mat", guid_for("mat:ArenaFloor"), [1.0, 1.0, 1.0, 1.0], 0.0, 0.92,
                   cast_shadows=False, receive_shadows=True,
                   base_texture=tex("ArenaFloorBase"), normal_texture=tex("ArenaFloorNormal"),
                   metallic_roughness_texture=tex("ArenaFloorMR"))
    write_material(mats / "Ramp.mat", guid_for("mat:Ramp"), [1.0, 1.0, 1.0, 1.0], 0.0, 0.85,
                   cast_shadows=True, receive_shadows=True,
                   base_texture=tex("RampBase"), normal_texture=tex("RampNormal"),
                   metallic_roughness_texture=tex("RampMR"))
    write_material(mats / "Pillar.mat", guid_for("mat:Pillar"), [1.0, 1.0, 1.0, 1.0], 0.1, 0.8,
                   cast_shadows=True, receive_shadows=True,
                   base_texture=tex("PillarBase"), normal_texture=tex("PillarNormal"),
                   metallic_roughness_texture=tex("PillarMR"))
    write_material(mats / "Hero.mat", guid_for("mat:Hero"), [1.0, 1.0, 1.0, 1.0], 0.1, 0.55,
                   cast_shadows=True, receive_shadows=True,
                   base_texture=tex("HeroBase"), normal_texture=tex("HeroNormal"),
                   metallic_roughness_texture=tex("HeroMR"))
    # Deliberately unreferenced (PKG-02 prune fixture)
    write_material(mats / "UnusedProp.mat", guid_for("mat:UnusedProp"), [1.0, 0.0, 1.0, 1.0], 0.0, 0.5,
                   cast_shadows=True, receive_shadows=True)

    # AnimMontage assets (.montage) — real AssetRef dual-write drives .anim/.skel closure.
    def montage_doc(name: str, clip_name: str, sections: list[dict], notifies: list[dict], blend_in: float, blend_out: float) -> dict:
        clip_entry = anims[clip_name]
        return {
            "type": "cascaded.animation.montage",
            "version": 1,
            "assetGuid": guid_for(f"montage:{name}"),
            "data": {
                "Name": name,
                "Clip": {"guid": clip_entry["assetGuid"], "path": clip_entry["productPath"]},
                "Sections": sections,
                "NotifyStates": notifies,
                "BlendIn": blend_in,
                "BlendOut": blend_out,
                "Loop": False,
            },
        }

    montages = ca / "Animations"
    write_json(montages / "AttackLight.montage", montage_doc(
        "AttackLight", "AttackLight",
        [{"Name": "Attack", "StartTime": 0.0, "EndTime": 0.6, "RateScale": 1.0, "Clip": None}],
        [{"Name": "HitboxActive", "StartTime": 0.12, "EndTime": 0.35}],
        0.05, 0.12))
    write_json(montages / "Dodge.montage", montage_doc(
        "Dodge", "Dodge",
        [{"Name": "Dodge", "StartTime": 0.0, "EndTime": 0.45, "RateScale": 1.0, "Clip": None}],
        [{"Name": "Invulnerable", "StartTime": 0.05, "EndTime": 0.30}],
        0.04, 0.10))

    # Audio cues (.cue) referencing real .aud products.
    cue_dir = ca / "Audio"
    write_cue(cue_dir / "Footstep.cue", guid_for("cue:Footstep"), [aud("Footstep")], 0.8, 0.12)
    write_cue(cue_dir / "AttackSwing.cue", guid_for("cue:AttackSwing"), [aud("AttackSwing")], 1.0, 0.15)
    write_cue(cue_dir / "Dodge.cue", guid_for("cue:Dodge"), [aud("Dodge")], 0.9, 0.2)

    # RuntimeUI HUD + pause overlay.
    ui = ca / "UI"
    write_text(ui / "Hud.rml", HUD_RML)
    write_text(ui / "Hud.rcss", HUD_RCSS)

    # Scene (v5, dual-write AssetRefs).
    scene = build_scene(
        hero_mesh, hero_skel, anims["Idle"], floor_mesh, ramp_mesh, pillar_mesh,
        guid_for("cue:Footstep"), guid_for("cue:AttackSwing"), guid_for("cue:Dodge"),
        guid_for("montage:AttackLight"), guid_for("montage:Dodge"))
    write_json(ca / "Scenes" / "Arena.scene", scene)

    return {
        "hero_mesh": hero_mesh, "hero_skel": hero_skel, "anims": anims,
        "floor_mesh": floor_mesh, "ramp_mesh": ramp_mesh, "pillar_mesh": pillar_mesh,
        "unused_mesh": unused_mesh, "unused_aud": aud("UnusedSfx"),
    }


HUD_RML = """<rml>
<head>
    <title>ActionVerticalSlice3D HUD</title>
    <link type="text/rcss" href="Hud.rcss" />
</head>
<body data-model="hud">
    <div class="hud-bar">
        <div class="hud-title">Action Vertical Slice</div>
        <div class="hud-stat">
            <span class="hud-state">{{ state_text }}</span>
            <span class="hud-sep">|</span>
            <span>{{ speed_text }}</span>
        </div>
        <div class="hud-stat">
            <span>{{ montage_text }}</span>
            <span class="hud-sep">|</span>
            <span>{{ hitbox_text }}</span>
        </div>
        <div class="hud-stat">
            <span>{{ stamina_text }}</span>
            <span class="hud-sep">|</span>
            <span>{{ ik_text }}</span>
        </div>
        <div class="hud-hints">WASD 移动 · Shift 奔跑 · Space 跳跃 · J 轻击 · K 闪避 · Esc 暂停</div>
    </div>

    <div class="pause-backdrop" data-if="is_paused">
        <div class="pause-card">
            <div class="pause-header">已暂停</div>
            <div class="pause-sub">Action Vertical Slice</div>
            <div class="pause-actions">
                <button class="btn-primary" data-event-click="resume('btn')">继续游戏</button>
            </div>
        </div>
    </div>
</body>
</rml>
"""

HUD_RCSS = """/* Hud.rcss — ActionVerticalSlice3D HUD + Pause Overlay */

body, div, button {
    display: block;
}

span {
    display: inline;
}

body {
    margin: 0;
    padding: 0;
    width: 100%;
    height: 100%;
    pointer-events: none;
    font-family: sans-serif;
    font-size: 13px;
    color: #eef4ff;
}

.hud-bar {
    position: absolute;
    left: 12px;
    top: 10px;
    display: flex;
    flex-direction: column;
    gap: 3px;
    padding: 8px 12px;
    background-color: rgba(14, 20, 32, 200);
    border: 1px rgba(110, 175, 255, 120);
    border-radius: 6px;
    pointer-events: auto;
}

.hud-title {
    font-size: 14px;
    font-weight: bold;
    color: #7cc4ff;
}

.hud-state {
    color: #ffd166;
    font-weight: bold;
}

.hud-stat {
    display: flex;
    flex-direction: row;
    gap: 6px;
    font-size: 12px;
    color: #d6e4f8;
}

.hud-sep {
    color: rgba(180, 200, 230, 120);
}

.hud-hints {
    font-size: 11px;
    color: rgba(196, 212, 236, 190);
}

.pause-backdrop {
    position: absolute;
    left: 0;
    top: 0;
    width: 100%;
    height: 100%;
    display: flex;
    justify-content: center;
    align-items: center;
    background-color: rgba(8, 12, 20, 205);
    pointer-events: auto;
}

.pause-card {
    width: 280px;
    display: flex;
    flex-direction: column;
    gap: 10px;
    padding: 16px 18px;
    background-color: rgba(20, 28, 42, 242);
    border: 1px rgba(120, 180, 255, 150);
    border-radius: 8px;
}

.pause-header {
    font-size: 17px;
    font-weight: bold;
    color: #ffffff;
    text-align: center;
}

.pause-sub {
    font-size: 12px;
    color: #9fc4f0;
    text-align: center;
}

.pause-actions {
    display: flex;
    flex-direction: row;
    justify-content: center;
    gap: 10px;
    margin-top: 4px;
}

.btn-primary {
    flex: 1;
    padding: 7px 10px;
    text-align: center;
    border-radius: 5px;
    font-size: 13px;
    color: #ffffff;
    background-color: #2c7be5;
    border: 1px #64a8ff;
}
"""


def build_scene(hero_mesh, hero_skel, idle_anim, floor_mesh, ramp_mesh, pillar_mesh,
                footstep_cue_guid, attack_cue_guid, dodge_cue_guid,
                attack_montage_guid, dodge_montage_guid) -> dict:
    def asset_ref(entry):
        return {"guid": entry["assetGuid"], "path": entry["productPath"]}

    def mesh_renderer(entry):
        return {
            "shaderPath": "Shaders/ForwardPbr",
            "meshPath": entry["productPath"],
            "meshGuid": entry["assetGuid"],
            "color": [1.0, 1.0, 1.0],
        }

    def binding(mat_name: str):
        return {
            "type": "cascaded.rendering.pbr_material_binding",
            "version": 1,
            "data": {"Material": {"guid": guid_for(f"mat:{mat_name}"), "path": f"Materials/{mat_name}.mat"}},
        }

    def box_collider(half, center=(0.0, 0.0, 0.0)):
        return {
            "type": "physics.box_collider",
            "version": 1,
            "data": {"HalfExtents": list(half), "Center": list(center), "Layer": 0, "Friction": 0.6, "Restitution": 0.0},
        }

    entities = [
        {
            "id": "10000000-0000-4000-8000-000000000001",
            "name": "Sun",
            "transform": {"position": [0.0, 6.0, 0.0], "rotation": [-0.9, -0.45, 0.0], "scale": [1.0, 1.0, 1.0]},
            "components": [
                {
                    "type": "cascaded.rendering.directional_light",
                    "version": 1,
                    "data": {
                        "Color": [1.0, 0.96, 0.88],
                        "Intensity": 3.2,
                        "AmbientColor": [0.14, 0.17, 0.22],
                        "AmbientIntensity": 1.0,
                        "CastShadows": True,
                        "ShadowOrthoExtent": 14.0,
                        "ShadowDepthBias": 0.0015,
                        "ShadowNormalBias": 0.02,
                    },
                },
                {
                    "type": "cascaded.rendering.environment_lighting",
                    "version": 1,
                    "data": {
                        "SkyZenithColor": [0.16, 0.34, 0.68],
                        "SkyHorizonColor": [0.58, 0.73, 0.90],
                        "GroundColor": [0.18, 0.16, 0.14],
                        "EnvironmentIntensity": 0.85,
                        "SunDiskSize": 0.025,
                        "RenderSky": True,
                        "Exposure": 1.0,
                        "BloomThreshold": 1.35,
                        "BloomIntensity": 0.16,
                    },
                },
            ],
        },
        {
            "id": "10000000-0000-4000-8000-000000000010",
            "name": "ArenaTorchLight",
            "transform": {"position": [1.8, 2.2, 3.2], "rotation": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
            "components": [{
                "type": "cascaded.rendering.point_light",
                "version": 1,
                "data": {
                    "Color": [1.0, 0.56, 0.22],
                    "Intensity": 7.5,
                    "Range": 9.0,
                    "Enabled": True,
                },
            }],
        },
        {
            "id": "10000000-0000-4000-8000-000000000011",
            "name": "RampSpotLight",
            "transform": {"position": [0.0, 4.4, 2.4], "rotation": [-1.25, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
            "components": [{
                "type": "cascaded.rendering.spot_light",
                "version": 1,
                "data": {
                    "Color": [0.75, 0.88, 1.0],
                    "Intensity": 10.0,
                    "Range": 12.0,
                    "InnerConeDegrees": 18.0,
                    "OuterConeDegrees": 36.0,
                    "Enabled": True,
                },
            }],
        },
        {
            "id": "10000000-0000-4000-8000-000000000002",
            "name": "ArenaFloor",
            "transform": {"position": [0.0, 0.0, 0.0], "rotation": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
            "meshRenderer": mesh_renderer(floor_mesh),
            "components": [binding("ArenaFloor"), box_collider((12.0, 0.25, 12.0), (0.0, -0.25, 0.0))],
        },
        {
            "id": "10000000-0000-4000-8000-000000000003",
            "name": "Ramp",
            "transform": {"position": [0.0, 1.1031, 0.7], "rotation": [0.34906585, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
            "meshRenderer": mesh_renderer(ramp_mesh),
            "components": [binding("Ramp"), box_collider((1.6, 0.1, 3.5))],
        },
        {
            "id": "10000000-0000-4000-8000-000000000004",
            "name": "Pillar",
            "transform": {"position": [2.6, 1.25, 2.5], "rotation": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
            "meshRenderer": mesh_renderer(pillar_mesh),
            "components": [binding("Pillar"), box_collider((0.5, 1.25, 0.5))],
        },
        {
            "id": "10000000-0000-4000-8000-000000000005",
            "name": "Hero",
            "transform": {"position": [0.0, 0.85, 5.6], "rotation": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
            "components": [
                {
                    "type": "cascaded.animation.skinned_mesh_renderer",
                    "version": 1,
                    "data": {
                        "Mesh": asset_ref(hero_mesh),
                        "Skeleton": asset_ref(hero_skel),
                        "TintColor": [1.0, 1.0, 1.0],
                        "CastShadows": True,
                    },
                },
                {
                    "type": "cascaded.animation.animator",
                    "version": 1,
                    "data": {
                        "Skeleton": asset_ref(hero_skel),
                        "DefaultClip": asset_ref(idle_anim),
                        "Speed": 1.0,
                        "Loop": True,
                        "PlayOnStart": True,
                    },
                },
                {
                    "type": "physics.character",
                    "version": 1,
                    "data": {
                        "HalfHeight": 0.5,
                        "Radius": 0.35,
                        "MoveSpeed": 3.6,
                        "JumpHeight": 1.3,
                        "Gravity": 20.0,
                        "MaxSlopeDegrees": 50.0,
                        "PushStrength": 8.0,
                        "SkinWidth": 0.02,
                        "GroundSnapDistance": 0.08,
                    },
                },
                binding("Hero"),
                {
                    "type": "action.animation_refs",
                    "version": 1,
                    "data": {
                        "AttackMontage": {"guid": attack_montage_guid, "path": "Animations/AttackLight.montage"},
                        "DodgeMontage": {"guid": dodge_montage_guid, "path": "Animations/Dodge.montage"},
                    },
                },
                {
                    "type": "audio.listener",
                    "version": 1,
                    "data": {"Active": True, "MasterGain": 1.0},
                },
            ],
            "scripts": [{"id": "action.player", "enabled": True, "fields": {}}],
        },
        {
            "id": "10000000-0000-4000-8000-000000000006",
            "name": "FootstepAudio",
            "transform": {"position": [0.0, 0.85, 5.6], "rotation": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
            "components": [{
                "type": "audio.source",
                "version": 1,
                "data": {
                    "Cue": {"guid": footstep_cue_guid, "path": "Audio/Footstep.cue"},
                    "FallbackClipPath": "",
                    "PlayOnStart": False,
                    "Loop": False,
                    "Volume": 0.8,
                    "Pitch": 1.0,
                    "Spatial": True,
                    "MinDistance": 6.0,
                    "MaxDistance": 35.0,
                    "Bus": "Sfx",
                    "Occlusion": 0.0,
                },
            }],
        },
        {
            "id": "10000000-0000-4000-8000-000000000007",
            "name": "AttackAudio",
            "transform": {"position": [0.0, 0.85, 5.6], "rotation": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
            "components": [{
                "type": "audio.source",
                "version": 1,
                "data": {
                    "Cue": {"guid": attack_cue_guid, "path": "Audio/AttackSwing.cue"},
                    "FallbackClipPath": "",
                    "PlayOnStart": False,
                    "Loop": False,
                    "Volume": 1.0,
                    "Pitch": 1.0,
                    "Spatial": True,
                    "MinDistance": 6.0,
                    "MaxDistance": 35.0,
                    "Bus": "Sfx",
                    "Occlusion": 0.0,
                },
            }],
        },
        {
            "id": "10000000-0000-4000-8000-000000000008",
            "name": "DodgeAudio",
            "transform": {"position": [0.0, 0.85, 5.6], "rotation": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
            "components": [{
                "type": "audio.source",
                "version": 1,
                "data": {
                    "Cue": {"guid": dodge_cue_guid, "path": "Audio/Dodge.cue"},
                    "FallbackClipPath": "",
                    "PlayOnStart": False,
                    "Loop": False,
                    "Volume": 0.9,
                    "Pitch": 1.0,
                    "Spatial": True,
                    "MinDistance": 6.0,
                    "MaxDistance": 35.0,
                    "Bus": "Sfx",
                    "Occlusion": 0.0,
                },
            }],
        },
        {
            "id": "10000000-0000-4000-8000-000000000009",
            "name": "Hud",
            "transform": {"position": [0.0, 0.0, 0.0], "rotation": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
            "components": [{
                "type": "ui.document",
                "version": 1,
                "data": {
                    "DocumentPath": "UI/Hud.rml",
                    "VisibleOnStart": True,
                    "BlockGameplayInput": False,
                    "SortOrder": 0,
                },
            }],
        },
    ]
    return {
        "formatVersion": 5,
        "assetGuid": guid_for("scene:Arena"),
        "scene": {"name": "Arena", "entities": entities},
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Build Samples/ActionVerticalSlice3D")
    parser.add_argument("--build-dir", default=str(REPO_ROOT / "out" / "build" / "x64-relWithDebugInfo"))
    parser.add_argument("--output", default=str(REPO_ROOT / "out" / "samples" / "ActionVerticalSlice3D"))
    parser.add_argument("--skip-generate", action="store_true")
    parser.add_argument("--rebuild-jolt", action="store_true")
    parser.add_argument("--rebuild-audio", action="store_true")
    parser.add_argument("--rebuild-ui", action="store_true")
    args = parser.parse_args()

    engine_build = Path(args.build_dir).resolve()
    bin_dir = engine_build / "bin"
    host_asm = bin_dir / "Scripting.Managed.dll"
    if not host_asm.is_file():
        raise SystemExit(f"ERROR: Missing engine host assembly {host_asm}. Build engine first.")
    editor_exe = bin_dir / "CascadedEditor.exe"
    if not editor_exe.is_file():
        raise SystemExit(f"ERROR: Missing {editor_exe}")
    slc = bin_dir / "ShaderLibraryCompiler.exe"
    if not slc.is_file():
        raise SystemExit(f"ERROR: Missing {slc}")
    output_dir = Path(args.output).resolve()
    output_dir.mkdir(parents=True, exist_ok=True)

    # 1. Deterministic source assets
    if not args.skip_generate:
        generate_sources(SAMPLE_DIR)
    print("[ActionSlice] 1/5 deterministic source assets generated (Hero.glb, arena GLBs, PNG textures, WAV audio)", flush=True)

    # 2. Build GameScripts.dll (+ sibling Cascaded.*.dll) and copy native package DLLs
    native_specs = [
        ("CascadedJoltNative.dll", [REPO_ROOT / "out" / "jolt" / "CascadedJoltNative.dll",
                                    REPO_ROOT / "out" / "jolt" / "Release" / "CascadedJoltNative.dll"],
         ["cmake", "-S", str(REPO_ROOT / "Packages" / "Jolt"), "-B", str(REPO_ROOT / "out" / "jolt"), "-DCA_JOLT_TESTS=ON"],
         ["cmake", "--build", str(REPO_ROOT / "out" / "jolt"), "--config", "Release"], args.rebuild_jolt),
        ("CascadedAudioNative.dll", [REPO_ROOT / "out" / "audio" / "Release" / "CascadedAudioNative.dll",
                                     REPO_ROOT / "out" / "audio" / "CascadedAudioNative.dll"],
         ["cmake", "-S", str(REPO_ROOT / "Packages" / "Audio"), "-B", str(REPO_ROOT / "out" / "audio"), "-DCA_AUDIO_TESTS=ON"],
         ["cmake", "--build", str(REPO_ROOT / "out" / "audio"), "--config", "Release"], args.rebuild_audio),
        ("CascadedRuntimeUiNative.dll", [REPO_ROOT / "out" / "runtimeui" / "Release" / "CascadedRuntimeUiNative.dll",
                                         REPO_ROOT / "out" / "runtimeui" / "CascadedRuntimeUiNative.dll"],
         ["cmake", "-S", str(REPO_ROOT / "Packages" / "RuntimeUI"), "-B", str(REPO_ROOT / "out" / "runtimeui"), "-DCA_RUNTIME_UI_TESTS=ON"],
         ["cmake", "--build", str(REPO_ROOT / "out" / "runtimeui"), "--config", "Release"], args.rebuild_ui),
    ]
    native_dlls = []
    for name, candidates, cfg, build, rebuild in native_specs:
        if rebuild:
            for c in candidates:
                if c.is_file():
                    c.unlink()
        dll = ensure_native_dll(candidates, cfg, build, name)
        native_dlls.append((name, dll))

    csproj = SAMPLE_DIR / "Scripting" / "Game" / "Cascaded.Game.csproj"
    run([
        "dotnet", "build", str(csproj),
        "-p:NuGetAudit=false",
        f"-p:GameHostAssembly={host_asm}",
        "-o", str(output_dir),
        "-v", "minimal",
    ], cwd=REPO_ROOT)
    for name, dll in native_dlls:
        shutil.copy2(dll, output_dir / name)
    stale_reload = SAMPLE_DIR / ".cascaded" / "shader-reload"
    if stale_reload.is_dir():
        shutil.rmtree(stale_reload, ignore_errors=True)
    print(f"[ActionSlice] 2/5 GameScripts.dll built -> {output_dir} (+ native DLLs)", flush=True)

    # 3. Real engine import pipeline
    run([str(editor_exe), "--project", str(SAMPLE_DIR), "--import-artifacts"], cwd=REPO_ROOT)
    manifest_path = SAMPLE_DIR / "AssetArtifacts.json"
    if not manifest_path.is_file():
        raise SystemExit(f"ERROR: --import-artifacts did not write {manifest_path}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    entries = manifest["entries"]
    print(f"[ActionSlice] 3/5 real import pipeline wrote {len(entries)} manifest entries", flush=True)

    # 4. Authored runtime assets driven by real manifest GUIDs/product paths
    info = write_authored_assets(SAMPLE_DIR, entries)
    print(f"[ActionSlice] 4/5 authored materials/montages/cues/HUD/scene; hero mesh={info['hero_mesh']['productPath']}", flush=True)
    print(f"[ActionSlice]     anims: " + ", ".join(
        f"{k}={v['productPath']}" for k, v in sorted(info["anims"].items())), flush=True)

    # 5. Dual-backend project ShaderLibrary compile
    ca = SAMPLE_DIR / "CAAssets"
    cache_dir = SAMPLE_DIR / ".cascaded" / "shader-cache"
    cache_dir.mkdir(parents=True, exist_ok=True)
    for host in ("Vulkan", "D3D12"):
        res = subprocess.run(
            [str(slc), "--host", host, str(SAMPLE_DIR / "CAResources"), str(ca), str(cache_dir)],
            cwd=str(slc.parent), capture_output=True, text=True)
        if res.stdout:
            print(res.stdout.rstrip())
        if res.stderr:
            print(res.stderr.rstrip(), file=sys.stderr)
        if res.returncode != 0:
            raise SystemExit(res.returncode)
        log = (res.stdout + "\n" + res.stderr).lower()
        if "warning" in log or "error" in log:
            raise SystemExit(f"ERROR: [{host}] shader compile produced warnings/errors")
    print("[ActionSlice] 5/5 Vulkan + D3D12 ShaderLibraries compiled cleanly", flush=True)
    print(f"[ActionSlice] DONE: {SAMPLE_DIR} (assembly {output_dir / 'GameScripts.dll'})", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
