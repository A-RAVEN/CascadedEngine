#!/usr/bin/env python3
"""RENDER-01 Dual-Backend Forward PBR & Main Directional Shadow Pixel Oracle.

Verifies end-to-end without stealing OS focus:
1. Engine SDK staging includes the pure-managed Rendering package (Cascaded.Rendering.dll +
   ForwardPbr.slang / ShadowDepth.slang / PbrCommon.hslang resources).
2. ForwardPbr.slang + ShadowDepth.slang compile cleanly on BOTH Vulkan (SPIR-V) and D3D12 (DXIL)
   with 0 warnings/errors (real ShaderLibraryCompiler.exe runs outside the shader source tree).
3. External project (template 3d, packages Math3D,Rendering) imports programmatic PNG textures
   (2x2 red/green checker + unused) and programmatic glTF meshes (quad with TANGENT, UV sphere
   without TANGENT -> w=0 fallback), authors .mat assets and a Main.scene that uses
   DirectionalLight + PbrMaterialBinding components.
4. Standalone export with --prune-assets keeps the .scene -> .mat -> .tex closure, prunes the
   unreferenced .mat/.tex and leaks no source .png/.glb; a clean 2D project export carries zero
   Cascaded.Rendering.dll (PKG-03 purity).
5. Exported CascadedPlayer.exe runs on BOTH Vulkan and D3D12 (headless + --background-input RPC):
   - textured quad quadrants show the exact red/green texel colours (real PNG UV sampling);
   - glossy metal sphere peak highlight is clearly brighter than the rough dielectric sphere;
   - the occluder's main-light shadow region on the ground is significantly darker than lit ground;
   - steady-state extraSubmits == 0 and structAllocs == 0;
   - Debug validation layer / D3D12 debug layer reports 0 errors.
"""

import argparse
import ctypes
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
import time
import uuid
import zlib
from pathlib import Path

sys.dont_write_bytecode = True

REPO_ROOT = Path(__file__).resolve().parents[1]

# Camera shared by the fixture GameProject and the oracle projection (world-space constants).
CAM_POS = (0.0, 2.6, 8.5)
CAM_TARGET = (0.0, 1.2, 0.0)
CAM_FOV = 55.0
LIGHT_ROTATION = (-0.9, -0.45, 0.0)
OCCLUDER_CENTER = (-0.4, 1.4, 0.8)
METAL_CENTER = (1.5, 1.45, 0.4)
ROUGH_CENTER = (3.4, 1.45, 0.4)
SPHERE_RADIUS = 0.75


def run(cmd: list[str], cwd: Path, env: dict[str, str] | None = None, timeout: int = 300) -> subprocess.CompletedProcess[str]:
    child_env = dict(os.environ if env is None else env)
    child_env.setdefault("PYTHONIOENCODING", "utf-8")
    child_env.setdefault("PYTHONUTF8", "1")
    res = subprocess.run(cmd, cwd=cwd, env=child_env, text=True, capture_output=True, timeout=timeout)
    if res.returncode != 0:
        raise RuntimeError(
            f"Command failed (rc={res.returncode}): {' '.join(cmd)}\n"
            f"--- STDOUT ---\n{res.stdout}\n--- STDERR ---\n{res.stderr}"
        )
    return res


def read_png_rgba(path: Path) -> tuple[int, int, bytes]:
    raw = path.read_bytes()
    assert raw[:8] == b"\x89PNG\r\n\x1a\n", f"Not a PNG: {path}"
    pos = 8
    w = h = 0
    color_type = 6
    idat = bytearray()
    while pos < len(raw):
        length = struct.unpack_from(">I", raw, pos)[0]
        ctype = raw[pos + 4 : pos + 8]
        data = raw[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            w, h, bit_depth, color_type = struct.unpack_from(">IIBB", data, 0)
            assert bit_depth == 8 and color_type in (2, 6), f"Unsupported PNG mode: {bit_depth}/{color_type}"
        elif ctype == b"IDAT":
            idat.extend(data)
        elif ctype == b"IEND":
            break
    bpp = 4 if color_type == 6 else 3
    stride = w * bpp
    decomp = zlib.decompress(bytes(idat))
    out = bytearray(w * h * 4)
    prev = bytearray(stride)
    src_off = 0
    for y in range(h):
        ftype = decomp[src_off]
        src_off += 1
        row = bytearray(decomp[src_off : src_off + stride])
        src_off += stride
        for x in range(stride):
            a = row[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if ftype == 1:
                row[x] = (row[x] + a) & 0xFF
            elif ftype == 2:
                row[x] = (row[x] + b) & 0xFF
            elif ftype == 3:
                row[x] = (row[x] + ((a + b) >> 1)) & 0xFF
            elif ftype == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[x] = (row[x] + pr) & 0xFF
        prev = row
        dst_row = y * w * 4
        if bpp == 4:
            out[dst_row : dst_row + w * 4] = row
        else:
            for x in range(w):
                out[dst_row + x * 4 : dst_row + x * 4 + 3] = row[x * 3 : x * 3 + 3]
                out[dst_row + x * 4 + 3] = 255
    return w, h, bytes(out)


def write_png_rgba(path: Path, w: int, h: int, rgba: bytes) -> None:
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    raw = bytearray()
    for y in range(h):
        raw.append(0)
        raw.extend(rgba[y * w * 4 : (y + 1) * w * 4])
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + chunk(b"IEND", b"")
    )
    path.write_bytes(png)


def sample_region_rgb(rgba: bytes, w: int, h: int, cx: int, cy: int, radius: int = 2) -> tuple[float, float, float]:
    r_sum = g_sum = b_sum = 0.0
    cnt = 0
    for py in range(max(0, cy - radius), min(h, cy + radius + 1)):
        for px in range(max(0, cx - radius), min(w, cx + radius + 1)):
            off = (py * w + px) * 4
            r_sum += rgba[off]
            g_sum += rgba[off + 1]
            b_sum += rgba[off + 2]
            cnt += 1
    assert cnt > 0, f"sample point ({cx},{cy}) outside {w}x{h}"
    return r_sum / cnt, g_sum / cnt, b_sum / cnt


def luma(rgb: tuple[float, float, float]) -> float:
    return 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2]


def build_mesh_glb(positions: list[float], normals: list[float], uvs: list[float],
                   tangents: list[float] | None, indices: list[int]) -> bytes:
    buf = bytearray()
    views: list[dict] = []
    accessors: list[dict] = []
    attributes: dict[str, int] = {}
    vertex_count = len(positions) // 3

    def add_accessor(values: list[float] | list[int], fmt: str, component: int, count: int, kind: str,
                     minmax: bool = False) -> int:
        while len(buf) % 4 != 0:
            buf.append(0)
        off = len(buf)
        buf.extend(struct.pack(fmt, *values))
        views.append({"buffer": 0, "byteOffset": off, "byteLength": len(buf) - off})
        acc = {"bufferView": len(views) - 1, "componentType": component, "count": count, "type": kind}
        if minmax:
            vals = [values[i::3] for i in range(3)]
            acc["min"] = [min(v) for v in vals]
            acc["max"] = [max(v) for v in vals]
        accessors.append(acc)
        return len(accessors) - 1

    attributes["POSITION"] = add_accessor(positions, f"<{len(positions)}f", 5126, vertex_count, "VEC3", minmax=True)
    attributes["NORMAL"] = add_accessor(normals, f"<{len(normals)}f", 5126, vertex_count, "VEC3")
    attributes["TEXCOORD_0"] = add_accessor(uvs, f"<{len(uvs)}f", 5126, vertex_count, "VEC2")
    if tangents:
        attributes["TANGENT"] = add_accessor(tangents, f"<{len(tangents)}f", 5126, vertex_count, "VEC4")
    idx_acc = add_accessor(indices, f"<{len(indices)}I", 5125, len(indices), "SCALAR")
    gltf = {
        "asset": {"version": "2.0"},
        "buffers": [{"byteLength": len(buf)}],
        "bufferViews": views,
        "accessors": accessors,
        "meshes": [{"name": "FixtureMesh", "primitives": [{"attributes": attributes, "indices": idx_acc}]}],
        "nodes": [{"name": "FixtureMesh", "mesh": 0}],
    }
    jbytes = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
    while len(jbytes) % 4 != 0:
        jbytes += b" "
    while len(buf) % 4 != 0:
        buf.append(0)
    total = 12 + 8 + len(jbytes) + 8 + len(buf)
    return (
        struct.pack("<III", 0x46546C67, 2, total)
        + struct.pack("<II", len(jbytes), 0x4E4F534A)
        + jbytes
        + struct.pack("<II", len(buf), 0x004E4942)
        + bytes(buf)
    )


def build_quad_glb() -> bytes:
    """Unit quad in XY facing +Z with explicit TANGENT (1,0,0,1); uv (0,0) at top-left."""
    positions = [-0.5, -0.5, 0.0, 0.5, -0.5, 0.0, 0.5, 0.5, 0.0, -0.5, 0.5, 0.0]
    normals = [0.0, 0.0, 1.0] * 4
    uvs = [0.0, 1.0, 1.0, 1.0, 1.0, 0.0, 0.0, 0.0]
    tangents = [1.0, 0.0, 0.0, 1.0] * 4
    indices = [0, 1, 2, 0, 2, 3]
    return build_mesh_glb(positions, normals, uvs, tangents, indices)


def build_sphere_glb() -> bytes:
    """Unit-diameter UV sphere without TANGENT (exercises missing-tangent w=0 vertex-normal fallback)."""
    lat, lon = 10, 16
    positions: list[float] = []
    normals: list[float] = []
    uvs: list[float] = []
    indices: list[int] = []
    for i in range(lat + 1):
        theta = math.pi * i / lat
        for j in range(lon + 1):
            phi = 2.0 * math.pi * j / lon
            nx = math.sin(theta) * math.cos(phi)
            ny = math.cos(theta)
            nz = math.sin(theta) * math.sin(phi)
            positions += [nx * 0.5, ny * 0.5, nz * 0.5]
            normals += [nx, ny, nz]
            uvs += [j / lon, i / lat]
    for i in range(lat):
        for j in range(lon):
            a = i * (lon + 1) + j
            b = a + 1
            c = a + (lon + 1)
            d = c + 1
            indices += [a, b, c, b, d, c]
    return build_mesh_glb(positions, normals, uvs, None, indices)

GAME_SCRIPT_CS = r"""
using System;
using System.Numerics;
using Cascaded.Rendering;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace PbrCheck;

public sealed class PbrCheckProject : IGameScript, IProjectRendering, IProjectSceneComponents
{
    public void RegisterSceneComponents(SceneComponentRegistry registry) => RenderingSceneComponents.Register(registry);

    public void RegisterPipelines(RenderPipelines registrations)
    {
        registrations.RegisterGraph(ViewportPurpose.Preview, () => CreatePipeline());
        registrations.RegisterGraph(ViewportPurpose.Game, () => CreatePipeline());
    }

    private static IViewportPipeline CreatePipeline() => new PbrCheckPipeline(new ForwardPbrRenderer
    {
        ClearColor = new Vector3(0.02f, 0.03f, 0.08f),
        CameraProvider = (frame, scene) => PbrCheckPipeline.Camera,
    });

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}

internal sealed class PbrCheckPipeline : IViewportPipeline
{
    internal static readonly ForwardPbrCamera Camera = new(
        new Vector3(0f, 2.6f, 8.5f), new Vector3(0f, 1.2f, 0f), Vector3.UnitY, 55f, 0.1f, 100f);

    private readonly ForwardPbrRenderer renderer;
    private int frameIndex;

    public PbrCheckPipeline(ForwardPbrRenderer renderer) => this.renderer = renderer;

    public bool Render(ViewportFrame frame)
    {
        frameIndex++;
        bool ok = renderer.Render(frame);
        if (ok && frame.Width > 0 && frame.Height > 0)
        {
            Matrix4x4 vp = Camera.CreateViewProjection(frame.Width, frame.Height);
            static (int X, int Y) Project(Vector3 world, Matrix4x4 viewProj, uint w, uint h)
            {
                Vector4 clip = Vector4.Transform(new Vector4(world, 1f), viewProj);
                float ndcX = clip.X / clip.W;
                float ndcY = clip.Y / clip.W;
                return ((int)MathF.Round((ndcX * 0.5f + 0.5f) * w), (int)MathF.Round((0.5f - ndcY * 0.5f) * h));
            }
            static int PixelRadius(Vector3 center, float radius, Matrix4x4 viewProj, uint h)
            {
                Vector4 clip = Vector4.Transform(new Vector4(center, 1f), viewProj);
                float tanHalf = MathF.Tan(55f * MathF.PI / 360f);
                float ndcRadius = radius / (clip.W * tanHalf);
                return (int)MathF.Round(ndcRadius * (h * 0.5f));
            }

            // Checker quad at (-2.6, 1.5, 0) scaled (2, 2, 1): uv (0.25|0.75, 0.25|0.75) sample points.
            (int X, int Y) checkerTL = Project(new Vector3(-3.1f, 2.0f, 0f), vp, frame.Width, frame.Height);
            (int X, int Y) checkerTR = Project(new Vector3(-2.1f, 2.0f, 0f), vp, frame.Width, frame.Height);
            (int X, int Y) checkerBL = Project(new Vector3(-3.1f, 1.0f, 0f), vp, frame.Width, frame.Height);
            (int X, int Y) checkerBR = Project(new Vector3(-2.1f, 1.0f, 0f), vp, frame.Width, frame.Height);

            Vector3 metalCenter = new(1.5f, 1.45f, 0.4f);
            Vector3 roughCenter = new(3.4f, 1.45f, 0.4f);
            (int X, int Y) metal = Project(metalCenter, vp, frame.Width, frame.Height);
            (int X, int Y) rough = Project(roughCenter, vp, frame.Width, frame.Height);
            int metalR = PixelRadius(metalCenter, 0.75f, vp, frame.Height);
            int roughR = PixelRadius(roughCenter, 0.75f, vp, frame.Height);

            // Shadow landing point of the occluder centre on the ground plane (y = 0) along the light travel direction.
            Vector3 lightDir = ForwardPbrMath.GetLightDirection(new Transform
            {
                Rotation = SceneValues.Vec(-0.9f, -0.45f, 0f),
                Scale = SceneValues.Vec(1f, 1f, 1f),
            });
            Vector3 occluderCenter = new(-0.4f, 1.4f, 0.8f);
            Vector3 shadowPoint = occluderCenter + lightDir * (occluderCenter.Y / -lightDir.Y);
            (int X, int Y) shadow = Project(shadowPoint, vp, frame.Width, frame.Height);
            (int X, int Y) lit = Project(new Vector3(2.7f, 0f, 1.6f), vp, frame.Width, frame.Height);

            Console.WriteLine(
                $"PBR_ORACLE checkerTL=({checkerTL.X},{checkerTL.Y}) checkerTR=({checkerTR.X},{checkerTR.Y}) " +
                $"checkerBL=({checkerBL.X},{checkerBL.Y}) checkerBR=({checkerBR.X},{checkerBR.Y}) " +
                $"metal=({metal.X},{metal.Y},{metalR}) rough=({rough.X},{rough.Y},{roughR}) " +
                $"shadow=({shadow.X},{shadow.Y}) lit=({lit.X},{lit.Y}) " +
                $"extraSubmits={renderer.LastExtraUploadSubmissions} structAllocs={renderer.LastShaderStructAllocations} " +
                $"shadowEnabled={(renderer.LastShadowEnabled ? 1 : 0)} draws={renderer.LastDrawCount} " +
                $"frame={frameIndex} size={frame.Width}x{frame.Height}");
            Console.Out.Flush();
        }
        return ok;
    }

    public void Dispose() => renderer.Dispose();
}
"""

def write_material(path: Path, guid: str, base_color: list[float], metallic: float, roughness: float,
                   cast_shadows: bool, receive_shadows: bool, base_texture: dict | None) -> None:
    data = {
        "BaseColorFactor": base_color,
        "MetallicFactor": metallic,
        "RoughnessFactor": roughness,
        "AlphaCutoff": 0.0,
        "DoubleSided": False,
        "CastShadows": cast_shadows,
        "ReceiveShadows": receive_shadows,
        "BaseColorTexture": base_texture,
        "NormalTexture": None,
        "MetallicRoughnessTexture": None,
    }
    doc = {"type": "cascaded.rendering.pbr", "version": 1, "assetGuid": guid, "data": data}
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(doc, indent=2), encoding="utf-8")


def find_manifest_product(entries: list[dict], source_rel: str, want_ext: str) -> dict:
    matches = [
        e for e in entries
        if str(e.get("sourcePath", "")) == source_rel
        and str(e.get("productPath", "")).lower().endswith(want_ext)
    ]
    assert matches, (
        f"Missing manifest product for {source_rel} ({want_ext}); "
        f"entries={[(e.get('sourcePath'), e.get('productPath'), e.get('subAssetKey')) for e in entries]}"
    )
    return matches[0]


def parse_oracle(line: str) -> dict[str, object]:
    def point(tag: str) -> tuple[int, ...]:
        token = line.split(f"{tag}=(")[1].split(")")[0]
        return tuple(int(v) for v in token.split(","))

    result: dict[str, object] = {
        "checkerTL": point("checkerTL"),
        "checkerTR": point("checkerTR"),
        "checkerBL": point("checkerBL"),
        "checkerBR": point("checkerBR"),
        "metal": point("metal"),
        "rough": point("rough"),
        "shadow": point("shadow"),
        "lit": point("lit"),
    }
    for key in ("extraSubmits", "structAllocs", "shadowEnabled", "draws", "frame"):
        result[key] = int(line.split(f"{key}=")[1].split()[0])
    return result


def assert_no_validation_errors(text: str, backend: str, label: str) -> None:
    low = text.lower()
    markers = ["vuid-", "validation error", "d3d12 error", "d3d12_message_id", "device removed", "device lost"]
    hits = [m for m in markers if m in low]
    assert not hits, f"[{backend}:{label}] validation/error markers detected {hits}:\n{text[-3000:]}"


def verify_oracle_png(png_path: Path, oracle: dict[str, object], backend: str, label: str) -> str:
    w, h, rgba = read_png_rgba(png_path)

    def rgb(x: int, y: int, radius: int = 2) -> tuple[float, float, float]:
        return sample_region_rgb(rgba, w, h, x, y, radius)

    # Clear colour corner (upper-left above the ground horizon): dark blue.
    r_bg, g_bg, b_bg = rgb(8, 8)
    assert r_bg < 50 and g_bg < 50 and b_bg < 110 and b_bg > r_bg + 4, (
        f"[{backend}:{label}] background expected dark blue clear, got RGB=({r_bg:.1f},{g_bg:.1f},{b_bg:.1f})"
    )

    # Real PNG checker texture UV sampling: TL=RED, TR=GREEN, BL=GREEN, BR=RED.
    def check_red(px: int, py: int, tag: str) -> tuple[float, float, float]:
        r, g, b = rgb(px, py)
        assert r > 110 and r > g + 60 and r > b + 60, (
            f"[{backend}:{label}] {tag}({px},{py}) expected RED texel, got RGB=({r:.1f},{g:.1f},{b:.1f})"
        )
        return r, g, b

    def check_green(px: int, py: int, tag: str) -> tuple[float, float, float]:
        r, g, b = rgb(px, py)
        assert g > 110 and g > r + 60 and g > b + 60, (
            f"[{backend}:{label}] {tag}({px},{py}) expected GREEN texel, got RGB=({r:.1f},{g:.1f},{b:.1f})"
        )
        return r, g, b

    tl = check_red(*oracle["checkerTL"], "TL")
    tr = check_green(*oracle["checkerTR"], "TR")
    bl = check_green(*oracle["checkerBL"], "BL")
    br = check_red(*oracle["checkerBR"], "BR")

    # Metal vs rough sphere peak highlight contrast (sphere discs sampled exhaustively).
    def peak(cx: int, cy: int, radius: int) -> tuple[float, tuple[int, int, int]]:
        half = max(4, int(radius * 0.72))
        best = -1.0
        best_rgb = (0, 0, 0)
        for py in range(max(0, cy - half), min(h, cy + half + 1)):
            for px in range(max(0, cx - half), min(w, cx + half + 1)):
                off = (py * w + px) * 4
                pixel = (rgba[off], rgba[off + 1], rgba[off + 2])
                value = luma(pixel)
                if value > best:
                    best = value
                    best_rgb = pixel
        return best, best_rgb

    mx, my, mr = oracle["metal"]
    rx, ry, rr = oracle["rough"]
    metal_peak, metal_rgb = peak(mx, my, mr)
    rough_peak, rough_rgb = peak(rx, ry, rr)
    assert rough_peak > 60.0, f"[{backend}:{label}] rough sphere not rendered, peak={rough_peak:.1f} RGB={rough_rgb}"
    assert metal_peak > 160.0, f"[{backend}:{label}] metal highlight missing, peak={metal_peak:.1f} RGB={metal_rgb}"
    assert metal_peak > rough_peak + 30.0, (
        f"[{backend}:{label}] metal highlight must clearly beat rough dielectric: "
        f"metal={metal_peak:.1f} RGB={metal_rgb} rough={rough_peak:.1f} RGB={rough_rgb}"
    )

    # Main-light occluder shadow on the ground receiver must be significantly darker than lit ground.
    sx, sy = oracle["shadow"]
    lx, ly = oracle["lit"]
    shadow_rgb = rgb(sx, sy)
    lit_rgb = rgb(lx, ly)
    shadow_luma = luma(shadow_rgb)
    lit_luma = luma(lit_rgb)
    assert shadow_luma < 90.0, (
        f"[{backend}:{label}] shadow({sx},{sy}) expected darker ambient-only ground, got RGB={shadow_rgb}"
    )
    assert lit_luma > shadow_luma + 45.0 and lit_luma > shadow_luma * 1.5, (
        f"[{backend}:{label}] lit({lx},{ly}) RGB={lit_rgb} luma={lit_luma:.1f} must clearly exceed "
        f"shadow({sx},{sy}) RGB={shadow_rgb} luma={shadow_luma:.1f}"
    )

    return (
        f"checkerTL={tl[0]:.0f},{tl[1]:.0f},{tl[2]:.0f} checkerTR={tr[0]:.0f},{tr[1]:.0f},{tr[2]:.0f} "
        f"metalPeak={metal_peak:.0f} roughPeak={rough_peak:.0f} "
        f"shadowLuma={shadow_luma:.0f} litLuma={lit_luma:.0f}"
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="RENDER-01 dual-backend forward PBR & shadow pixel oracle")
    parser.add_argument("--config", default="RelWithDebInfo", choices=["RelWithDebInfo", "Debug"])
    args = parser.parse_args()

    preset = "x64-relWithDebugInfo" if args.config == "RelWithDebInfo" else "x64-debug"
    build_dir = REPO_ROOT / "out" / "build" / preset
    bin_dir = build_dir / "bin"

    tmp_obj = tempfile.TemporaryDirectory(prefix="cascaded-render01-")
    tmp = tmp_obj.name
    try:
        tmp_root = Path(tmp)

        # 1. Stage SDK from the selected build config; Rendering package + shaders must be present.
        sdk_dir = tmp_root / "sdk"
        run([
            sys.executable, "-B", "Tools/stage_engine_sdk.py",
            "--build-dir", str(build_dir), "--config", args.config, "--output", str(sdk_dir),
        ], REPO_ROOT)
        rendering_sdk = sdk_dir / "sdk" / "packages" / "Rendering"
        assert (rendering_sdk / "Cascaded.Rendering.dll").is_file(), "SDK missing Cascaded.Rendering.dll"
        for shader in ("ForwardPbr.slang", "ShadowDepth.slang", "PbrCommon.hslang"):
            assert (rendering_sdk / "resources" / "Shaders" / shader).is_file(), f"SDK missing Rendering shader {shader}"
        print("[RENDER-01] 1/5 SDK staged with Rendering package + shaders", flush=True)

        # 2. Create external 3D project with Math3D,Rendering and author programmatic assets.
        proj_dir = tmp_root / "PbrDemo"
        run([
            sys.executable, "-B", str(sdk_dir / "tools" / "cascaded_project.py"),
            "new", str(proj_dir), "--name", "PbrDemo", "--template", "3d",
            "--packages", "Math3D,Rendering", "--engine-sdk", str(sdk_dir),
        ], REPO_ROOT)
        for shader in ("ForwardPbr.slang", "ShadowDepth.slang", "PbrCommon.hslang"):
            assert (proj_dir / "CAResources" / "Shaders" / shader).is_file(), f"project missing package shader {shader}"

        tex_src = proj_dir / "CAResources" / "Textures"
        tex_src.mkdir(parents=True, exist_ok=True)
        # 2x2 RGBA checker: row0 = red, green; row1 = green, red.
        checker_rgba = bytes([
            255, 0, 0, 255, 0, 255, 0, 255,
            0, 255, 0, 255, 255, 0, 0, 255,
        ])
        write_png_rgba(tex_src / "Albedo.png", 2, 2, checker_rgba)
        write_png_rgba(tex_src / "Unused.png", 1, 1, bytes([128, 128, 128, 255]))

        model_src = proj_dir / "CAResources" / "Models"
        model_src.mkdir(parents=True, exist_ok=True)
        (model_src / "Quad.glb").write_bytes(build_quad_glb())
        (model_src / "Sphere.glb").write_bytes(build_sphere_glb())

        game_dir = proj_dir / "CAResources" / "Game"
        for cs in list(game_dir.glob("*.cs")):
            cs.unlink()
        (game_dir / "PbrCheckProject.cs").write_text(GAME_SCRIPT_CS, encoding="utf-8")

        # Import source PNG/GLB through the real editor pipeline -> .tex / .mesh + manifest entries.
        run([str(bin_dir / "CascadedEditor.exe"), "--project", str(proj_dir), "--import-artifacts"], REPO_ROOT)
        manifest = json.loads((proj_dir / "AssetArtifacts.json").read_text(encoding="utf-8"))
        entries = manifest["entries"]
        quad_entry = find_manifest_product(entries, "Models/Quad.glb", ".mesh")
        sphere_entry = find_manifest_product(entries, "Models/Sphere.glb", ".mesh")
        albedo_entry = find_manifest_product(entries, "Textures/Albedo.png", ".tex")
        unused_tex_entry = find_manifest_product(entries, "Textures/Unused.png", ".tex")

        # Author .mat assets (embedded-header structured JSON in CAAssets/, never imported).
        mats_dir = proj_dir / "CAAssets" / "Materials"
        mat_guids = {name: str(uuid.uuid4()) for name in
                     ("Checker", "Metal", "Rough", "Ground", "Occluder", "Unused")}
        albedo_ref = {"guid": albedo_entry["assetGuid"], "path": albedo_entry["productPath"]}
        unused_tex_ref = {"guid": unused_tex_entry["assetGuid"], "path": unused_tex_entry["productPath"]}
        write_material(mats_dir / "Checker.mat", mat_guids["Checker"], [1.0, 1.0, 1.0, 1.0], 0.0, 0.9,
                       cast_shadows=True, receive_shadows=True, base_texture=albedo_ref)
        write_material(mats_dir / "Metal.mat", mat_guids["Metal"], [0.25, 0.25, 0.25, 1.0], 1.0, 0.2,
                       cast_shadows=True, receive_shadows=True, base_texture=None)
        write_material(mats_dir / "Rough.mat", mat_guids["Rough"], [0.25, 0.25, 0.25, 1.0], 0.0, 0.9,
                       cast_shadows=True, receive_shadows=True, base_texture=None)
        write_material(mats_dir / "Ground.mat", mat_guids["Ground"], [0.55, 0.55, 0.55, 1.0], 0.0, 0.95,
                       cast_shadows=False, receive_shadows=True, base_texture=None)
        write_material(mats_dir / "Occluder.mat", mat_guids["Occluder"], [0.35, 0.35, 0.35, 1.0], 0.0, 0.9,
                       cast_shadows=True, receive_shadows=True, base_texture=None)
        write_material(mats_dir / "Unused.mat", mat_guids["Unused"], [1.0, 0.0, 1.0, 1.0], 0.0, 0.5,
                       cast_shadows=True, receive_shadows=True, base_texture=unused_tex_ref)

        def binding(mat: str) -> dict:
            return {
                "type": "cascaded.rendering.pbr_material_binding",
                "version": 1,
                "data": {"Material": {"guid": mat_guids[mat], "path": f"Materials/{mat}.mat"}},
            }

        def mesh_renderer(mesh_entry: dict) -> dict:
            return {
                "shaderPath": "Shaders/ForwardPbr",
                "meshPath": mesh_entry["productPath"],
                "meshGuid": mesh_entry["assetGuid"],
                "color": [1.0, 1.0, 1.0],
            }

        def entity(index: int, name: str, pos: list[float], rot: list[float], scale: list[float],
                   mesh: dict | None, mat: str | None, components: list[dict] | None = None) -> dict:
            item = {
                "id": f"10000000-0000-4000-8000-{index:012d}",
                "name": name,
                "transform": {"position": pos, "rotation": rot, "scale": scale},
                "components": components or [],
            }
            if mesh is not None:
                item["meshRenderer"] = mesh_renderer(mesh)
            if mat is not None:
                item["components"] = [binding(mat)] + item["components"]
            return item

        sun_components = [{
            "type": "cascaded.rendering.directional_light",
            "version": 1,
            "data": {
                "Color": [1.0, 1.0, 1.0],
                "Intensity": 3.0,
                "AmbientColor": [0.05, 0.06, 0.08],
                "AmbientIntensity": 1.0,
                "CastShadows": True,
                "ShadowOrthoExtent": 8.0,
                "ShadowDepthBias": 0.0015,
                "ShadowNormalBias": 0.02,
            },
        }]
        scene_doc = {
            "formatVersion": 5,
            "assetGuid": str(uuid.uuid4()),
            "scene": {
                "name": "Main",
                "entities": [
                    entity(1, "Sun", [0.0, 3.0, 0.0], list(LIGHT_ROTATION), [1.0, 1.0, 1.0],
                           None, None, components=sun_components),
                    entity(2, "Ground", [0.0, 0.0, 0.0], [-math.pi / 2.0, 0.0, 0.0], [9.0, 6.0, 1.0],
                           quad_entry, "Ground"),
                    entity(3, "CheckerQuad", [-2.6, 1.5, 0.0], [0.0, 0.0, 0.0], [2.0, 2.0, 1.0],
                           quad_entry, "Checker"),
                    entity(4, "MetalSphere", list(METAL_CENTER), [0.0, 0.0, 0.0], [1.5, 1.5, 1.5],
                           sphere_entry, "Metal"),
                    entity(5, "RoughSphere", list(ROUGH_CENTER), [0.0, 0.0, 0.0], [1.5, 1.5, 1.5],
                           sphere_entry, "Rough"),
                    entity(6, "Occluder", list(OCCLUDER_CENTER), [0.0, 0.0, 0.0], [1.3, 1.3, 1.0],
                           quad_entry, "Occluder"),
                ],
            },
        }
        scene_path = proj_dir / "CAAssets" / "Scenes" / "Main.scene"
        scene_path.parent.mkdir(parents=True, exist_ok=True)
        scene_path.write_text(json.dumps(scene_doc, indent=2), encoding="utf-8")

        # Explicit zero-warning shader compilation on BOTH hosts (cache outside the shader source tree).
        slc = bin_dir / "ShaderLibraryCompiler.exe"
        for host in ("Vulkan", "D3D12"):
            shad_assets = tmp_root / f"shad-assets-{host}"
            shad_cache = tmp_root / f"shad-cache-{host}"
            shad_assets.mkdir(parents=True, exist_ok=True)
            shad_cache.mkdir(parents=True, exist_ok=True)
            res = run([str(slc), "--host", host, str(proj_dir / "CAResources"), str(shad_assets), str(shad_cache)],
                      tmp_root, timeout=120)
            shader_log = (res.stdout + "\n" + res.stderr).lower()
            assert "warning" not in shader_log and "error" not in shader_log, (
                f"[{host}] ForwardPbr/ShadowDepth shader compile produced warnings/errors:\n{res.stdout}\n{res.stderr}"
            )
        print("[RENDER-01] 2/5 ForwardPbr.slang + ShadowDepth.slang compiled cleanly on Vulkan SPIR-V & D3D12 DXIL", flush=True)

        # 3. Validate assets & build the project (compiles game scripts against Cascaded.Rendering.dll + project shaders).
        run([sys.executable, "-B", str(sdk_dir / "tools" / "check_assets.py"),
             "--project", str(proj_dir), "--verify-artifact-hashes"], REPO_ROOT)
        build_res = run([
            sys.executable, "-B", str(sdk_dir / "tools" / "cascaded_project.py"),
            "build", str(proj_dir), "--engine-sdk", str(sdk_dir), "--backend", "all",
        ], REPO_ROOT)
        assert "warning" not in build_res.stderr.lower(), f"Shader warnings detected:\n{build_res.stderr}"
        print("[RENDER-01] 3/5 check_assets PASS + project build (Cascaded.Rendering.dll reference + shaders) PASS", flush=True)

        # 4. Export with --prune-assets: .scene -> .mat -> .tex closure kept, unreferenced assets pruned.
        export_dir = tmp_root / "export-pbr"
        run([
            sys.executable, "-B", str(sdk_dir / "tools" / "export_standalone.py"),
            "--project", str(proj_dir), "--output", str(export_dir),
            "--backend", "all", "--prune-assets", "--engine-sdk", str(sdk_dir),
        ], REPO_ROOT)
        assert (export_dir / "Game" / "Cascaded.Rendering.dll").is_file(), "Missing Cascaded.Rendering.dll in exported game"
        exported_assets = export_dir / "CAAssets"
        for rel in ("Scenes/Main.scene", quad_entry["productPath"], sphere_entry["productPath"],
                    "Materials/Checker.mat", "Materials/Metal.mat", "Materials/Rough.mat",
                    "Materials/Ground.mat", "Materials/Occluder.mat",
                    albedo_entry["productPath"]):
            assert (exported_assets / rel).is_file(), f"Prune closure dropped referenced asset {rel}"
        assert not (exported_assets / "Materials" / "Unused.mat").exists(), "Unused.mat was not pruned"
        assert not (exported_assets / unused_tex_entry["productPath"]).exists(), "Unused.tex was not pruned"
        assert not list(export_dir.rglob("*.glb")), "Raw .glb leaked into export"
        assert not list(exported_assets.rglob("*.png")), "Raw .png leaked into export"

        # PKG-03 purity: clean 2D project export must carry zero Cascaded.Rendering.dll.
        proj_2d = tmp_root / "Plain2D"
        run([
            sys.executable, "-B", str(sdk_dir / "tools" / "cascaded_project.py"),
            "new", str(proj_2d), "--name", "Plain2D", "--template", "2d", "--engine-sdk", str(sdk_dir),
        ], REPO_ROOT)
        run([
            sys.executable, "-B", str(sdk_dir / "tools" / "cascaded_project.py"),
            "build", str(proj_2d), "--engine-sdk", str(sdk_dir), "--backend", "vulkan",
        ], REPO_ROOT)
        export_2d = tmp_root / "export-2d"
        run([
            sys.executable, "-B", str(sdk_dir / "tools" / "export_standalone.py"),
            "--project", str(proj_2d), "--output", str(export_2d),
            "--backend", "vulkan", "--engine-sdk", str(sdk_dir),
        ], REPO_ROOT)
        assert not list(export_2d.rglob("*Rendering*")), "Cascaded.Rendering leaked into clean 2D export"
        print("[RENDER-01] 4/5 Standalone export pruning (.scene->.mat->.tex) & PKG-03 2D purity PASS", flush=True)

        # 5. Dual-backend (Vulkan & D3D12) GPU pixel oracle, steady-state metrics, validation layer & background input.
        clean_env = {k: v for k, v in os.environ.items() if not k.upper().startswith("CASCADED_")}
        for backend in ("vulkan", "d3d12"):
            shot_path = tmp_root / f"pbr_{backend}.png"
            player_res = run([
                str(export_dir / "CascadedPlayer.exe"),
                "--backend", backend,
                "--headless", "6",
                "--screenshot", str(shot_path),
            ], export_dir, env=clean_env, timeout=120)
            combined = player_res.stdout + "\n" + player_res.stderr
            oracle_lines = [ln.strip() for ln in combined.splitlines() if "PBR_ORACLE" in ln]
            oracle_line = oracle_lines[-1] if oracle_lines else None
            assert oracle_line is not None, f"[{backend}] Missing PBR_ORACLE output:\n{combined}"
            assert_no_validation_errors(combined, backend, "headless")
            oracle = parse_oracle(oracle_line)
            assert oracle["frame"] >= 2, f"[{backend}] Expected steady-state frame after warmup: {oracle_line}"
            assert oracle["extraSubmits"] == 0, f"[{backend}] Expected extraSubmits=0: {oracle_line}"
            assert oracle["structAllocs"] == 0, f"[{backend}] Expected steady-state structAllocs=0: {oracle_line}"
            assert oracle["shadowEnabled"] == 1, f"[{backend}] Expected shadow pass enabled: {oracle_line}"
            assert oracle["draws"] == 5, f"[{backend}] Expected 5 PBR draws: {oracle_line}"
            summary = verify_oracle_png(shot_path, oracle, backend, "headless")
            print(f"[RENDER-01] 4/5 [{backend}] headless GPU pixel oracle PASS: {summary}", flush=True)

            # Live --background-input + player.screenshot RPC (zero focus theft, steady-state metrics).
            sys.path.insert(0, str(REPO_ROOT / "Tools"))
            import cascaded as cascaded_cli  # noqa: E402
            user32 = ctypes.windll.user32
            bg_inst_dir = tmp_root / f"bg-inst-{backend}"
            bg_inst_dir.mkdir(parents=True, exist_ok=True)
            bg_env = dict(clean_env)
            bg_env["CASCADED_INSTANCE_DIR"] = str(bg_inst_dir)
            bg_shot = tmp_root / f"pbr_bg_{backend}.png"
            bg_out_log = tmp_root / f"bg_{backend}.out.log"
            bg_err_log = tmp_root / f"bg_{backend}.err.log"
            with bg_out_log.open("w", encoding="utf-8", errors="replace") as bg_out, \
                 bg_err_log.open("w", encoding="utf-8", errors="replace") as bg_err:
                bg_proc = subprocess.Popen(
                    [str(export_dir / "CascadedPlayer.exe"), "--backend", backend, "--background-input"],
                    cwd=str(export_dir), env=bg_env, stdout=bg_out, stderr=bg_err,
                )
                try:
                    pipe_name = ""
                    deadline = time.monotonic() + 30.0
                    while time.monotonic() < deadline:
                        assert bg_proc.poll() is None, f"[{backend}:bg] exited early rc={bg_proc.returncode}"
                        for jf in bg_inst_dir.glob("*.json"):
                            try:
                                meta = json.loads(jf.read_text(encoding="utf-8"))
                                if int(meta.get("pid", 0)) == bg_proc.pid and meta.get("pipeName"):
                                    pipe_name = str(meta["pipeName"])
                                    break
                            except Exception:
                                pass
                        if pipe_name:
                            break
                        time.sleep(0.05)
                    assert pipe_name, f"[{backend}:bg] CommandBus pipe did not appear"
                    time.sleep(0.8)
                    fg = user32.GetForegroundWindow()
                    fg_pid = ctypes.c_ulong(0)
                    if fg:
                        user32.GetWindowThreadProcessId(ctypes.c_void_p(fg), ctypes.byref(fg_pid))
                    assert int(fg_pid.value) != bg_proc.pid, f"[{backend}:bg] stole OS foreground focus!"
                    resp = cascaded_cli.rpc_call(
                        pipe_name, "player.screenshot", {"path": str(bg_shot).replace("\\", "/")}, 15000)
                    assert "error" not in resp, f"[{backend}:bg] player.screenshot failed: {resp}"
                finally:
                    bg_proc.terminate()
                    try:
                        bg_proc.wait(timeout=5)
                    except Exception:
                        bg_proc.kill()
            bg_text = (bg_out_log.read_text(encoding="utf-8", errors="replace") + "\n" +
                       bg_err_log.read_text(encoding="utf-8", errors="replace"))
            assert_no_validation_errors(bg_text, backend, "background-input")
            bg_oracle_lines = [ln.strip() for ln in bg_text.splitlines() if "PBR_ORACLE" in ln]
            bg_oracle_line = bg_oracle_lines[-1] if bg_oracle_lines else oracle_line
            bg_oracle = parse_oracle(bg_oracle_line)
            assert bg_oracle["frame"] >= 2 and bg_oracle["extraSubmits"] == 0 and bg_oracle["structAllocs"] == 0, (
                f"[{backend}:bg] steady-state metrics regressed: {bg_oracle_line}"
            )
            bg_summary = verify_oracle_png(bg_shot, bg_oracle, backend, "background-input")
            print(f"[RENDER-01] 5/5 [{backend}] --background-input pixel oracle PASS (0 focus theft): {bg_summary}", flush=True)

        print("PASS check_forward_pbr: dual-backend forward PBR + main shadow oracle, prune closure, PKG-03 purity & validation layer verified")
        return 0
    finally:
        if os.environ.get("CASCADED_RENDER01_KEEP") == "1":
            if hasattr(tmp_obj, "_finalizer"):
                tmp_obj._finalizer.detach()
            print(f"[RENDER-01] kept temp dir: {tmp}", flush=True)
        else:
            tmp_obj.cleanup()


if __name__ == "__main__":
    raise SystemExit(main())