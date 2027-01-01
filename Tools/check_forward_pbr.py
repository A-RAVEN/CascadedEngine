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
6. Dev-mode CascadedPlayer.exe (--project on the editor dual-root layout: CAAssets + CAResources +
   AssetArtifacts.json) runs Scenes/Refs.scene on BOTH Vulkan and D3D12: material and texture
   AssetRefs authored in editor styles (.png+guid, guid-only, stale path+guid, .tex+guid, legacy
   path-only material and missing refs) resolve through the public AssetDatabase.ResolveReference /
   Prepare contracts and render the expected red/green/blue/yellow swatches (default fallback for
   missing material), with shadows disabled (1x1 R32 fallback texture) and steady-state metrics.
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
            // Reference-resolution swatch centers (Refs.scene: 5 quads at x=-3.2..3.2, y=1.5, z=0).
            (int X, int Y) s0 = Project(new Vector3(-3.2f, 1.5f, 0f), vp, frame.Width, frame.Height);
            (int X, int Y) s1 = Project(new Vector3(-1.6f, 1.5f, 0f), vp, frame.Width, frame.Height);
            (int X, int Y) s2 = Project(new Vector3(0f, 1.5f, 0f), vp, frame.Width, frame.Height);
            (int X, int Y) s3 = Project(new Vector3(1.6f, 1.5f, 0f), vp, frame.Width, frame.Height);
            (int X, int Y) s4 = Project(new Vector3(3.2f, 1.5f, 0f), vp, frame.Width, frame.Height);
            Console.WriteLine(
                $"PBR_REFS alpha=({s0.X},{s0.Y}) beta=({s1.X},{s1.Y}) gamma=({s2.X},{s2.Y}) " +
                $"delta=({s3.X},{s3.Y}) missing=({s4.X},{s4.Y}) " +
                $"extraSubmits={renderer.LastExtraUploadSubmissions} structAllocs={renderer.LastShaderStructAllocations} " +
                $"shadowEnabled={(renderer.LastShadowEnabled ? 1 : 0)} draws={renderer.LastDrawCount} " +
                $"frame={frameIndex} size={frame.Width}x{frame.Height}");
            // Feature-coverage scene (Features.scene): NormalTexture, MetallicRoughnessTexture & AlphaTest shadow cutout.
            (int X, int Y) fFlatN = Project(new Vector3(-3.0f, 1.8f, 0f), vp, frame.Width, frame.Height);
            (int X, int Y) fTiltN = Project(new Vector3(-1.4f, 1.8f, 0f), vp, frame.Width, frame.Height);
            Vector3 fMetalTexPos = new(1.4f, 1.5f, 0.4f);
            Vector3 fRoughTexPos = new(3.3f, 1.5f, 0.4f);
            (int X, int Y) fMetalTex = Project(fMetalTexPos, vp, frame.Width, frame.Height);
            (int X, int Y) fRoughTex = Project(fRoughTexPos, vp, frame.Width, frame.Height);
            int fMetalTexR = PixelRadius(fMetalTexPos, 0.75f, vp, frame.Height);
            int fRoughTexR = PixelRadius(fRoughTexPos, 0.75f, vp, frame.Height);
            Vector3 cutoutCenter = new(-0.2f, 1.4f, 1.2f);
            Vector3 cutoutHoleGround = cutoutCenter + lightDir * (cutoutCenter.Y / -lightDir.Y);
            Vector3 cutoutBorderWorld = cutoutCenter + new Vector3(-0.78f, 0f, 0f);
            Vector3 cutoutBorderGround = cutoutBorderWorld + lightDir * (cutoutBorderWorld.Y / -lightDir.Y);
            (int X, int Y) fHoleG = Project(cutoutHoleGround, vp, frame.Width, frame.Height);
            (int X, int Y) fBorderG = Project(cutoutBorderGround, vp, frame.Width, frame.Height);
            (int X, int Y) fCutoutCenter = Project(cutoutCenter, vp, frame.Width, frame.Height);
            Console.WriteLine(
                $"PBR_FEATURES flatN=({fFlatN.X},{fFlatN.Y}) tiltN=({fTiltN.X},{fTiltN.Y}) " +
                $"metalTex=({fMetalTex.X},{fMetalTex.Y},{fMetalTexR}) roughTex=({fRoughTex.X},{fRoughTex.Y},{fRoughTexR}) " +
                $"holeGround=({fHoleG.X},{fHoleG.Y}) borderShadow=({fBorderG.X},{fBorderG.Y}) cutoutCenter=({fCutoutCenter.X},{fCutoutCenter.Y}) " +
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
                   cast_shadows: bool, receive_shadows: bool, base_texture: dict | None,
                   alpha_cutoff: float = 0.0, double_sided: bool = False,
                   normal_texture: dict | None = None,
                   metallic_roughness_texture: dict | None = None) -> None:
    data = {
        "BaseColorFactor": base_color,
        "MetallicFactor": metallic,
        "RoughnessFactor": roughness,
        "AlphaCutoff": alpha_cutoff,
        "DoubleSided": double_sided,
        "CastShadows": cast_shadows,
        "ReceiveShadows": receive_shadows,
        "BaseColorTexture": base_texture,
        "NormalTexture": normal_texture,
        "MetallicRoughnessTexture": metallic_roughness_texture,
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


def parse_refs(line: str) -> dict[str, object]:
    def point(tag: str) -> tuple[int, int]:
        token = line.split(f"{tag}=(")[1].split(")")[0]
        x, y = token.split(",")
        return int(x), int(y)

    result: dict[str, object] = {tag: point(tag) for tag in ("alpha", "beta", "gamma", "delta", "missing")}
    for key in ("extraSubmits", "structAllocs", "shadowEnabled", "draws", "frame"):
        result[key] = int(line.split(f"{key}=")[1].split()[0])
    return result


def verify_refs_png(png_path: Path, refs: dict[str, object], backend: str) -> str:
    w, h, rgba = read_png_rgba(png_path)

    def rgb(x: int, y: int, radius: int = 3) -> tuple[float, float, float]:
        return sample_region_rgb(rgba, w, h, x, y, radius)

    r_bg, g_bg, b_bg = rgb(8, 8)
    assert r_bg < 50 and g_bg < 50 and b_bg < 110 and b_bg > r_bg + 4, (
        f"[{backend}:refs] background expected dark blue clear, got RGB=({r_bg:.1f},{g_bg:.1f},{b_bg:.1f})"
    )

    def channels(tag: str) -> tuple[float, float, float]:
        px, py = refs[tag]
        return rgb(px, py)

    ar, ag, ab = channels("alpha")
    assert ar > 100 and ar > ag + 50 and ar > ab + 50, (
        f"[{backend}:refs] alpha(.png+guid -> Red.tex) expected RED swatch, got RGB=({ar:.1f},{ag:.1f},{ab:.1f})"
    )
    br, bg, bb = channels("beta")
    assert bg > 100 and bg > br + 50 and bg > bb + 50, (
        f"[{backend}:refs] beta(guid-only -> Green.tex) expected GREEN swatch, got RGB=({br:.1f},{bg:.1f},{bb:.1f})"
    )
    gr, gg, gb = channels("gamma")
    assert gb > 100 and gb > gr + 50 and gb > gg + 50, (
        f"[{backend}:refs] gamma(stale .png path + valid guid -> Blue.tex) expected BLUE swatch, got RGB=({gr:.1f},{gg:.1f},{gb:.1f})"
    )
    dr, dg, db = channels("delta")
    assert dr > 90 and dg > 90 and dr > db + 50 and dg > db + 50, (
        f"[{backend}:refs] delta(.tex+guid -> Yellow.tex) expected YELLOW swatch, got RGB=({dr:.1f},{dg:.1f},{db:.1f})"
    )
    mr, mg, mb = channels("missing")
    spread = max(mr, mg, mb) - min(mr, mg, mb)
    assert luma((mr, mg, mb)) > 70.0 and spread < 55.0, (
        f"[{backend}:refs] invalid/missing material target must fall back to neutral default material, "
        f"got RGB=({mr:.1f},{mg:.1f},{mb:.1f})"
    )
    return (
        f"alphaRGB=({ar:.0f},{ag:.0f},{ab:.0f}) betaRGB=({br:.0f},{bg:.0f},{bb:.0f}) "
        f"gammaRGB=({gr:.0f},{gg:.0f},{gb:.0f}) deltaRGB=({dr:.0f},{dg:.0f},{db:.0f}) "
        f"fallbackRGB=({mr:.0f},{mg:.0f},{mb:.0f})"
    )


def parse_features(line: str) -> dict[str, object]:
    def point(tag: str) -> tuple[int, ...]:
        token = line.split(f"{tag}=(")[1].split(")")[0]
        return tuple(int(v) for v in token.split(","))

    result: dict[str, object] = {
        tag: point(tag)
        for tag in ("flatN", "tiltN", "metalTex", "roughTex", "holeGround", "borderShadow", "cutoutCenter")
    }
    for key in ("extraSubmits", "structAllocs", "shadowEnabled", "draws", "frame"):
        result[key] = int(line.split(f"{key}=")[1].split()[0])
    return result


def verify_features_png(png_path: Path, feat: dict[str, object], backend: str) -> str:
    w, h, rgba = read_png_rgba(png_path)

    def rgb(x: int, y: int, radius: int = 2) -> tuple[float, float, float]:
        return sample_region_rgb(rgba, w, h, x, y, radius)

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

    flat_luma = luma(rgb(*feat["flatN"]))
    tilt_luma = luma(rgb(*feat["tiltN"]))
    assert abs(flat_luma - tilt_luma) >= 20.0, (
        f"[{backend}:features] NormalTexture did not shift lighting enough: "
        f"flatLuma={flat_luma:.1f} tiltLuma={tilt_luma:.1f}"
    )

    metal_peak, metal_rgb = peak(*feat["metalTex"])
    rough_peak, rough_rgb = peak(*feat["roughTex"])
    assert metal_peak > rough_peak + 30.0 and metal_peak > 150.0, (
        f"[{backend}:features] MetallicRoughnessTexture failed metal vs rough contrast: "
        f"metal={metal_peak:.1f} RGB={metal_rgb} rough={rough_peak:.1f} RGB={rough_rgb}"
    )

    hole_luma = luma(rgb(*feat["holeGround"], radius=2))
    border_luma = luma(rgb(*feat["borderShadow"], radius=2))
    assert border_luma < 90.0 and hole_luma > border_luma + 45.0, (
        f"[{backend}:features] AlphaTest shadow cutout failed: "
        f"holeGroundLuma={hole_luma:.1f} borderShadowLuma={border_luma:.1f}"
    )
    cc_r, cc_g, cc_b = rgb(*feat["cutoutCenter"], radius=2)
    assert cc_r - cc_b < 45.0, (
        f"[{backend}:features] AlphaTest forward discard failed (cutout center still red): "
        f"RGB=({cc_r:.1f},{cc_g:.1f},{cc_b:.1f})"
    )
    return (
        f"flatN={flat_luma:.0f} tiltN={tilt_luma:.0f} metalTexPeak={metal_peak:.0f} "
        f"roughTexPeak={rough_peak:.0f} cutoutHoleGround={hole_luma:.0f} cutoutBorderShadow={border_luma:.0f}"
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
        print("[RENDER-01] 1/6 SDK staged with Rendering package + shaders", flush=True)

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
        # Solid swatch textures for the dev-mode AssetRef resolution scene (editor-saved reference styles).
        for swatch_name, swatch_rgb in (
            ("Red", (255, 0, 0)), ("Green", (0, 255, 0)), ("Blue", (0, 0, 255)), ("Yellow", (255, 255, 0)),
        ):
            write_png_rgba(tex_src / f"{swatch_name}.png", 2, 2, bytes(list(swatch_rgb) + [255]) * 4)
        # Feature-coverage textures:
        #   TiltedNormal.png  -> tangent-space normal tilted strongly away from light (-X, -Y, +Z)
        #   MrMetal.png       -> G=Roughness(45/255), B=Metallic(255/255)
        #   MrRough.png       -> G=Roughness(240/255), B=Metallic(0/255)
        #   CutoutFrame.png   -> 64x64 solid red border (alpha=255) with transparent 32x32 center hole (alpha=0)
        write_png_rgba(tex_src / "TiltedNormal.png", 4, 4, bytes([20, 20, 140, 255]) * 16)
        write_png_rgba(tex_src / "MrMetal.png", 4, 4, bytes([0, 45, 255, 255]) * 16)
        write_png_rgba(tex_src / "MrRough.png", 4, 4, bytes([0, 240, 0, 255]) * 16)
        cutout_rgba = bytearray(64 * 64 * 4)
        for py in range(64):
            for px in range(64):
                in_hole = (16 <= px < 48) and (16 <= py < 48)
                off = (py * 64 + px) * 4
                cutout_rgba[off : off + 4] = bytes([230, 25, 25, 0 if in_hole else 255])
        write_png_rgba(tex_src / "CutoutFrame.png", 64, 64, bytes(cutout_rgba))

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
        red_entry = find_manifest_product(entries, "Textures/Red.png", ".tex")
        green_entry = find_manifest_product(entries, "Textures/Green.png", ".tex")
        blue_entry = find_manifest_product(entries, "Textures/Blue.png", ".tex")
        yellow_entry = find_manifest_product(entries, "Textures/Yellow.png", ".tex")
        tilted_n_entry = find_manifest_product(entries, "Textures/TiltedNormal.png", ".tex")
        mr_metal_entry = find_manifest_product(entries, "Textures/MrMetal.png", ".tex")
        mr_rough_entry = find_manifest_product(entries, "Textures/MrRough.png", ".tex")
        cutout_entry = find_manifest_product(entries, "Textures/CutoutFrame.png", ".tex")
        ref_mat_guids = {k: str(uuid.uuid4()) for k in ("alpha", "beta", "gamma", "delta")}
        feat_mat_guids = {k: str(uuid.uuid4()) for k in ("flatN", "tiltN", "metalTex", "roughTex", "cutout")}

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
        # Editor-saved AssetRef styles used by Scenes/Refs.scene (dev-mode dual-root regression):
        #   RefAlpha  -> texture {guid, .png source path}   (editor dual-write)
        #   RefBeta   -> texture {guid only}
        #   RefGamma  -> texture {guid, stale renamed .png path}
        #   RefDelta  -> texture {guid, .tex product path}  (export style)
        write_material(mats_dir / "RefAlpha.mat", ref_mat_guids["alpha"], [1.0, 1.0, 1.0, 1.0], 0.0, 0.9,
                       cast_shadows=False, receive_shadows=False,
                       base_texture={"guid": red_entry["assetGuid"], "path": "Textures/Red.png"})
        write_material(mats_dir / "RefBeta.mat", ref_mat_guids["beta"], [1.0, 1.0, 1.0, 1.0], 0.0, 0.9,
                       cast_shadows=False, receive_shadows=False,
                       base_texture={"guid": green_entry["assetGuid"]})
        write_material(mats_dir / "RefGamma.mat", ref_mat_guids["gamma"], [1.0, 1.0, 1.0, 1.0], 0.0, 0.9,
                       cast_shadows=False, receive_shadows=False,
                       base_texture={"guid": blue_entry["assetGuid"], "path": "Textures/Old/RenamedBlue.png"})
        write_material(mats_dir / "RefDelta.mat", ref_mat_guids["delta"], [1.0, 1.0, 1.0, 1.0], 0.0, 0.9,
                       cast_shadows=False, receive_shadows=False,
                       base_texture={"guid": yellow_entry["assetGuid"], "path": yellow_entry["productPath"]})
        # Feature-coverage materials (Features.scene: NormalTexture, MetallicRoughnessTexture, AlphaTest shadow).
        write_material(mats_dir / "FeatFlatN.mat", feat_mat_guids["flatN"], [0.65, 0.65, 0.65, 1.0], 0.0, 0.9,
                       cast_shadows=False, receive_shadows=False, base_texture=None)
        write_material(mats_dir / "FeatTiltN.mat", feat_mat_guids["tiltN"], [0.65, 0.65, 0.65, 1.0], 0.0, 0.9,
                       cast_shadows=False, receive_shadows=False, base_texture=None,
                       normal_texture={"guid": tilted_n_entry["assetGuid"], "path": tilted_n_entry["productPath"]})
        write_material(mats_dir / "FeatMetalTex.mat", feat_mat_guids["metalTex"], [0.25, 0.25, 0.25, 1.0], 1.0, 1.0,
                       cast_shadows=False, receive_shadows=False, base_texture=None,
                       metallic_roughness_texture={"guid": mr_metal_entry["assetGuid"], "path": mr_metal_entry["productPath"]})
        write_material(mats_dir / "FeatRoughTex.mat", feat_mat_guids["roughTex"], [0.25, 0.25, 0.25, 1.0], 1.0, 1.0,
                       cast_shadows=False, receive_shadows=False, base_texture=None,
                       metallic_roughness_texture={"guid": mr_rough_entry["assetGuid"], "path": mr_rough_entry["productPath"]})
        write_material(mats_dir / "FeatCutout.mat", feat_mat_guids["cutout"], [1.0, 1.0, 1.0, 1.0], 0.0, 0.9,
                       cast_shadows=True, receive_shadows=False,
                       base_texture={"guid": cutout_entry["assetGuid"], "path": cutout_entry["productPath"]},
                       alpha_cutoff=0.5, double_sided=True)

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

        # Refs.scene: dev-mode dual-root AssetRef resolution swatches (flat color material bindings).
        def ref_binding(material_ref: object) -> dict:
            return {
                "type": "cascaded.rendering.pbr_material_binding",
                "version": 1,
                "data": {"Material": material_ref},
            }

        sun_no_shadow_components = [{
            "type": "cascaded.rendering.directional_light",
            "version": 1,
            "data": {
                "Color": [1.0, 1.0, 1.0],
                "Intensity": 3.0,
                "AmbientColor": [0.05, 0.06, 0.08],
                "AmbientIntensity": 1.0,
                "CastShadows": False,
                "ShadowOrthoExtent": 8.0,
                "ShadowDepthBias": 0.0015,
                "ShadowNormalBias": 0.02,
            },
        }]
        # Negative fallback probe: a GUID-only material binding that resolves to a non-material product
        # (texture) fails closed inside the renderer's material loader and must fall back to the default
        # PBR material. (A truly unknown GUID would be rejected by check_assets.py's broken-ref gate.)
        invalid_mat_guid = yellow_entry["assetGuid"]
        refs_scene_doc = {
            "formatVersion": 5,
            "assetGuid": str(uuid.uuid4()),
            "scene": {
                "name": "Refs",
                "entities": [
                    entity(10, "SunNoShadow", [0.0, 3.0, 0.0], list(LIGHT_ROTATION), [1.0, 1.0, 1.0],
                           None, None, components=sun_no_shadow_components),
                    entity(11, "SwatchAlpha", [-3.2, 1.5, 0.0], [0.0, 0.0, 0.0], [1.2, 1.2, 1.0],
                           quad_entry, None, components=[ref_binding({"guid": ref_mat_guids["alpha"], "path": "Materials/RefAlpha.mat"})]),
                    entity(12, "SwatchBeta", [-1.6, 1.5, 0.0], [0.0, 0.0, 0.0], [1.2, 1.2, 1.0],
                           quad_entry, None, components=[ref_binding({"guid": ref_mat_guids["beta"]})]),
                    entity(13, "SwatchGamma", [0.0, 1.5, 0.0], [0.0, 0.0, 0.0], [1.2, 1.2, 1.0],
                           quad_entry, None, components=[ref_binding({"guid": ref_mat_guids["gamma"], "path": "Materials/Old/RefGammaMoved.mat"})]),
                    entity(14, "SwatchDelta", [1.6, 1.5, 0.0], [0.0, 0.0, 0.0], [1.2, 1.2, 1.0],
                           quad_entry, None, components=[ref_binding("Materials/RefDelta.mat")]),
                    entity(15, "SwatchMissing", [3.2, 1.5, 0.0], [0.0, 0.0, 0.0], [1.2, 1.2, 1.0],
                           quad_entry, None, components=[ref_binding({"guid": invalid_mat_guid})]),
                ],
            },
        }
        refs_scene_path = proj_dir / "CAAssets" / "Scenes" / "Refs.scene"
        refs_scene_path.write_text(json.dumps(refs_scene_doc, indent=2), encoding="utf-8")

        features_scene_doc = {
            "formatVersion": 5,
            "assetGuid": str(uuid.uuid4()),
            "scene": {
                "name": "Features",
                "entities": [
                    entity(20, "Sun", [0.0, 3.0, 0.0], list(LIGHT_ROTATION), [1.0, 1.0, 1.0],
                           None, None, components=sun_components),
                    entity(21, "Ground", [0.0, 0.0, 0.0], [-math.pi / 2.0, 0.0, 0.0], [9.0, 6.0, 1.0],
                           quad_entry, "Ground"),
                    entity(22, "FlatNormalQuad", [-3.0, 1.8, 0.0], [0.0, 0.0, 0.0], [1.2, 1.2, 1.0],
                           quad_entry, None, components=[ref_binding({"guid": feat_mat_guids["flatN"], "path": "Materials/FeatFlatN.mat"})]),
                    entity(23, "TiltedNormalQuad", [-1.4, 1.8, 0.0], [0.0, 0.0, 0.0], [1.2, 1.2, 1.0],
                           quad_entry, None, components=[ref_binding({"guid": feat_mat_guids["tiltN"], "path": "Materials/FeatTiltN.mat"})]),
                    entity(24, "MetalTexSphere", [1.4, 1.5, 0.4], [0.0, 0.0, 0.0], [1.5, 1.5, 1.5],
                           sphere_entry, None, components=[ref_binding({"guid": feat_mat_guids["metalTex"], "path": "Materials/FeatMetalTex.mat"})]),
                    entity(25, "RoughTexSphere", [3.3, 1.5, 0.4], [0.0, 0.0, 0.0], [1.5, 1.5, 1.5],
                           sphere_entry, None, components=[ref_binding({"guid": feat_mat_guids["roughTex"], "path": "Materials/FeatRoughTex.mat"})]),
                    entity(26, "CutoutOccluder", [-0.2, 1.4, 1.2], [0.0, 0.0, 0.0], [2.2, 2.2, 1.0],
                           quad_entry, None, components=[ref_binding({"guid": feat_mat_guids["cutout"], "path": "Materials/FeatCutout.mat"})]),
                ],
            },
        }
        (proj_dir / "CAAssets" / "Scenes" / "Features.scene").write_text(
            json.dumps(features_scene_doc, indent=2), encoding="utf-8")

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
        print("[RENDER-01] 2/6 ForwardPbr.slang + ShadowDepth.slang compiled cleanly on Vulkan SPIR-V & D3D12 DXIL", flush=True)

        # 3. Validate assets & build the project (compiles game scripts against Cascaded.Rendering.dll + project shaders).
        run([sys.executable, "-B", str(sdk_dir / "tools" / "check_assets.py"),
             "--project", str(proj_dir), "--verify-artifact-hashes"], REPO_ROOT)
        build_res = run([
            sys.executable, "-B", str(sdk_dir / "tools" / "cascaded_project.py"),
            "build", str(proj_dir), "--engine-sdk", str(sdk_dir), "--backend", "all",
        ], REPO_ROOT)
        assert "warning" not in build_res.stderr.lower(), f"Shader warnings detected:\n{build_res.stderr}"
        print("[RENDER-01] 3/6 check_assets PASS + project build (Cascaded.Rendering.dll reference + shaders) PASS", flush=True)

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
        print("[RENDER-01] 4/6 Standalone export pruning (.scene->.mat->.tex) & PKG-03 2D purity PASS", flush=True)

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
            print(f"[RENDER-01] 5/6 [{backend}] headless GPU pixel oracle PASS: {summary}", flush=True)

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
            assert bg_oracle_lines, f"[{backend}:bg] Missing PBR_ORACLE output:\n{bg_text}"
            bg_oracle_line = bg_oracle_lines[-1]
            bg_oracle = parse_oracle(bg_oracle_line)
            assert bg_oracle["frame"] >= 2 and bg_oracle["extraSubmits"] == 0 and bg_oracle["structAllocs"] == 0, (
                f"[{backend}:bg] steady-state metrics regressed: {bg_oracle_line}"
            )
            bg_summary = verify_oracle_png(bg_shot, bg_oracle, backend, "background-input")
            print(f"[RENDER-01] 5/6 [{backend}] --background-input pixel oracle PASS (0 focus theft): {bg_summary}", flush=True)

        # 6. Dev-mode player on the editor dual-root project (CAAssets + CAResources + AssetArtifacts.json):
        #    material/texture AssetRefs saved in editor styles (.png+guid, guid-only, stale path+guid, .tex+guid,
        #    legacy path-only material, missing material) must resolve via AssetDatabase.ResolveReference/Prepare.
        dev_assembly = proj_dir / ".cascaded" / "build" / "GameScripts.dll"
        assert dev_assembly.is_file(), f"Missing project GameScripts.dll at {dev_assembly}"
        assert (proj_dir / "AssetArtifacts.json").is_file(), "Missing AssetArtifacts.json for dual-root dev-mode check"
        assert (proj_dir / "CAResources").is_dir(), "Missing CAResources for dual-root dev-mode check"
        for backend in ("vulkan", "d3d12"):
            refs_shot = tmp_root / f"pbr_refs_{backend}.png"
            refs_res = run([
                str(bin_dir / "CascadedPlayer.exe"),
                "--project", str(proj_dir),
                "--scene", "Scenes/Refs.scene",
                "--assembly", str(dev_assembly),
                "--backend", backend,
                "--headless", "6",
                "--screenshot", str(refs_shot),
            ], proj_dir, env=clean_env, timeout=120)
            refs_text = refs_res.stdout + "\n" + refs_res.stderr
            assert_no_validation_errors(refs_text, backend, "dev-mode-refs")
            refs_lines = [ln.strip() for ln in refs_text.splitlines() if "PBR_REFS" in ln]
            refs_line = refs_lines[-1] if refs_lines else None
            assert refs_line is not None, f"[{backend}:refs] Missing PBR_REFS output:\n{refs_text}"
            refs = parse_refs(refs_line)
            assert refs["frame"] >= 2, f"[{backend}:refs] Expected steady-state frame: {refs_line}"
            assert refs["extraSubmits"] == 0 and refs["structAllocs"] == 0, (
                f"[{backend}:refs] steady-state metrics regressed: {refs_line}"
            )
            assert refs["shadowEnabled"] == 0, (
                f"[{backend}:refs] Refs scene disables shadows (1x1 R32 fallback texture path): {refs_line}"
            )
            assert refs["draws"] == 5, f"[{backend}:refs] Expected 5 swatch draws: {refs_line}"
            refs_summary = verify_refs_png(refs_shot, refs, backend)
            print(f"[RENDER-01] 6/7 [{backend}] dev-mode dual-root AssetRef resolution PASS: {refs_summary}", flush=True)

            # 7. Real GPU pixel verification for NormalTexture, MetallicRoughnessTexture & AlphaTest shadow cutout.
            feat_shot = tmp_root / f"pbr_features_{backend}.png"
            feat_res = run([
                str(bin_dir / "CascadedPlayer.exe"),
                "--project", str(proj_dir),
                "--scene", "Scenes/Features.scene",
                "--assembly", str(dev_assembly),
                "--backend", backend,
                "--headless", "6",
                "--screenshot", str(feat_shot),
            ], proj_dir, env=clean_env, timeout=120)
            feat_text = feat_res.stdout + "\n" + feat_res.stderr
            assert_no_validation_errors(feat_text, backend, "features")
            feat_lines = [ln.strip() for ln in feat_text.splitlines() if "PBR_FEATURES" in ln]
            assert feat_lines, f"[{backend}:features] Missing PBR_FEATURES output:\n{feat_text}"
            feat = parse_features(feat_lines[-1])
            assert feat["frame"] >= 2 and feat["extraSubmits"] == 0 and feat["structAllocs"] == 0, (
                f"[{backend}:features] steady-state metrics regressed: {feat_lines[-1]}"
            )
            assert feat["shadowEnabled"] == 1 and feat["draws"] == 6, (
                f"[{backend}:features] unexpected shadow/draws: {feat_lines[-1]}"
            )
            feat_summary = verify_features_png(feat_shot, feat, backend)
            print(f"[RENDER-01] 7/7 [{backend}] NormalTexture + MetallicRoughnessTexture + AlphaTest shadow PASS: {feat_summary}", flush=True)

        print("PASS check_forward_pbr: dual-backend forward PBR + main shadow oracle, prune closure, PKG-03 purity, "
              "validation layer & dev-mode dual-root AssetRef resolution verified")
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