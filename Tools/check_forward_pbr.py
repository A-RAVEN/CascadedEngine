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
7. RENDER-02 skinned forward PBR on BOTH Vulkan and D3D12: ForwardPbrSkinned.slang /
   ShadowDepthSkinned.slang compile cleanly; skinned PBR body + AlphaTest cutout casters render in
   bind vs rotated poses with dynamic main-light shadow / cutout shadow movement, empty-skin
   fallback renders with a synthesized identity skin stream, the single skin-matrix buffer grows
   2x (frame1 256/3 -> frame2 512/300 -> frame3+ 1024/600) with extraSubmits == 0 and
   structAllocs == 0, skinned-only casters enable shadows, and the Rendering-only export carries
   zero Cascaded.Animation.dll.
"""

import argparse
import ctypes
import json
import math
import os
import re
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
    res = subprocess.run(cmd, cwd=cwd, env=child_env, text=True, encoding="utf-8", errors="replace", capture_output=True, timeout=timeout)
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
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Numerics;
using Cascaded.Rendering;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace PbrCheck;

public sealed class PbrCheckProject : IGameScript, IProjectRendering, IProjectSceneComponents
{
    public void RegisterSceneComponents(SceneComponentRegistry registry) => RenderingSceneComponents.Register(registry);

    public void RegisterPipelines(RenderPipelines registrations)
    {
        // RENDER-02 D4: exercises the per-purpose factory overload (Preview/Game factories).
        ForwardPbrPipelines.Register(registrations, () => CreatePipeline(), () => CreatePipeline());
    }

    private static IViewportPipeline CreatePipeline()
    {
        var renderer = new ForwardPbrRenderer
        {
            ClearColor = new Vector3(0.02f, 0.03f, 0.08f),
            CameraProvider = (frame, scene) => PbrCheckPipeline.Camera,
        };
        var pipeline = new PbrCheckPipeline(renderer);
        renderer.CollectSkinnedDraws = pipeline.CollectSkinned;
        return pipeline;
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}

internal sealed class PbrCheckPipeline : IViewportPipeline
{
    internal static readonly ForwardPbrCamera Camera = new(
        new Vector3(0f, 2.6f, 8.5f), new Vector3(0f, 1.2f, 0f), Vector3.UnitY, 55f, 0.1f, 100f);

    private static readonly AssetRef<PbrMaterial> SkinBodyMat = AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/SkinBody.mat", null);
    private static readonly AssetRef<PbrMaterial> SkinCutoutMat = AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/SkinCutout.mat", null);
    private static readonly AssetRef<PbrMaterial> SkinFallbackMat = AssetRef<PbrMaterial>.FromKeyAndGuid("Materials/SkinFallback.mat", null);
    private static readonly Vector3 BodyBindCenter = new Vector3(-0.2f, 1.5f, 0.6f);
    private static readonly Vector3 BodyRotateCenter = new Vector3(2.2f, 1.5f, 0.6f);
    private static readonly Vector3 CutoutBindCenter = new Vector3(-3.2f, 1.55f, 0.85f);
    private static readonly Vector3 CutoutRotateCenter = new Vector3(-2.5f, 1.55f, 0.85f);
    private static readonly Vector3 LitGroundWorld = new Vector3(3.6f, 0f, 1.8f);
    private static readonly Mesh SkinnedQuad = BuildQuad(true);
    private static readonly Mesh EmptySkinQuad = BuildQuad(false);
    private static readonly Matrix4x4[] BindBodyMatrices = BuildBodyMatrices(false);
    private static readonly Matrix4x4[] RotateBodyMatrices = BuildBodyMatrices(true);
    private static readonly Matrix4x4[] BindCutoutMatrices = BuildCutoutMatrices(false);
    private static readonly Matrix4x4[] RotateCutoutMatrices = BuildCutoutMatrices(true);
    private static readonly Matrix4x4 FallbackModel =
        Matrix4x4.CreateScale(1f, 1f, 1f) * Matrix4x4.CreateTranslation(3.6f, 1.45f, 0.4f);

    private readonly ForwardPbrRenderer renderer;
    private int frameIndex;
    private string currentSkinnedScene = string.Empty;
    private bool skinnedRotated;
    private ReadOnlyMemory<Matrix4x4> bodySlice;
    private ReadOnlyMemory<Matrix4x4> cutoutSlice;

    public PbrCheckPipeline(ForwardPbrRenderer renderer) => this.renderer = renderer;

    private static void WriteFloat(byte[] buffer, int offset, float value) =>
        BinaryPrimitives.WriteSingleLittleEndian(buffer.AsSpan(offset), value);

    private static Mesh BuildQuad(bool withSkin)
    {
        var mesh = new Mesh
        {
            VertexCount = 4,
            IndexCount = 6,
            PositionStream = new byte[4 * (int)Mesh.PositionStreamStride],
            AttributeStream = new byte[4 * (int)Mesh.AttributeStreamStride],
            IndexData = new byte[6 * sizeof(uint)],
            SkinStream = withSkin ? new byte[4 * (int)Mesh.SkinStreamStride] : Array.Empty<byte>(),
        };
        Vector3[] positions =
        {
            new Vector3(-0.5f, -0.5f, 0f), new Vector3(0.5f, -0.5f, 0f),
            new Vector3(0.5f, 0.5f, 0f), new Vector3(-0.5f, 0.5f, 0f),
        };
        Vector2[] uvs = { new Vector2(0f, 1f), new Vector2(1f, 1f), new Vector2(1f, 0f), new Vector2(0f, 0f) };
        uint[] indices = { 0u, 1u, 2u, 0u, 2u, 3u };
        for (int i = 0; i < 4; ++i)
        {
            int po = i * (int)Mesh.PositionStreamStride;
            WriteFloat(mesh.PositionStream, po, positions[i].X);
            WriteFloat(mesh.PositionStream, po + 4, positions[i].Y);
            WriteFloat(mesh.PositionStream, po + 8, positions[i].Z);
            int ao = i * (int)Mesh.AttributeStreamStride;
            WriteFloat(mesh.AttributeStream, ao, 0f);
            WriteFloat(mesh.AttributeStream, ao + 4, 0f);
            WriteFloat(mesh.AttributeStream, ao + 8, 1f);
            WriteFloat(mesh.AttributeStream, ao + 12, uvs[i].X);
            WriteFloat(mesh.AttributeStream, ao + 16, uvs[i].Y);
            WriteFloat(mesh.AttributeStream, ao + 20, 1f);
            WriteFloat(mesh.AttributeStream, ao + 24, 0f);
            WriteFloat(mesh.AttributeStream, ao + 28, 0f);
            WriteFloat(mesh.AttributeStream, ao + 32, 1f);
            if (withSkin)
            {
                int so = i * (int)Mesh.SkinStreamStride;
                // Joint 0 weight 1; unused joints are deliberately out of range to exercise shader clamping.
                BinaryPrimitives.WriteUInt32LittleEndian(mesh.SkinStream.AsSpan(so), 0u | (5u << 16));
                BinaryPrimitives.WriteUInt32LittleEndian(mesh.SkinStream.AsSpan(so + 4), 7u | (9u << 16));
                WriteFloat(mesh.SkinStream, so + 8, 1f);
                WriteFloat(mesh.SkinStream, so + 12, 0f);
                WriteFloat(mesh.SkinStream, so + 16, 0f);
                WriteFloat(mesh.SkinStream, so + 20, 0f);
            }
        }
        for (int i = 0; i < indices.Length; ++i)
            BinaryPrimitives.WriteUInt32LittleEndian(mesh.IndexData.AsSpan(i * sizeof(uint)), indices[i]);
        return mesh;
    }

    private static Matrix4x4[] BuildBodyMatrices(bool rotated)
    {
        var matrices = new Matrix4x4[600];
        for (int i = 0; i < matrices.Length; ++i) matrices[i] = Matrix4x4.Identity;
        Matrix4x4 pose = Matrix4x4.CreateScale(1.6f, 1.6f, 1f);
        if (rotated) pose *= Matrix4x4.CreateRotationZ(0.9f);
        pose *= Matrix4x4.CreateTranslation(rotated ? BodyRotateCenter : BodyBindCenter);
        matrices[0] = pose;
        return matrices;
    }

    private static Matrix4x4[] BuildCutoutMatrices(bool rotated)
    {
        var matrices = new Matrix4x4[1];
        Matrix4x4 pose = Matrix4x4.CreateScale(1.6f, 1.6f, 1f);
        if (rotated) pose *= Matrix4x4.CreateRotationZ(0.6f);
        pose *= Matrix4x4.CreateTranslation(rotated ? CutoutRotateCenter : CutoutBindCenter);
        matrices[0] = pose;
        return matrices;
    }

    private void PrepareSkinned(string sceneName)
    {
        skinnedRotated = sceneName == "SkinnedRotate" || sceneName == "SkinnedAlpha";
        // Frame 1: 1 body matrix + 1 cutout + 1 empty-slice fallback = 3 uploaded;
        // Frame 2: 298 + 1 + 1 = 300 -> 256 grows to 512; Frame 3+: 598 + 1 + 1 = 600 -> 512 grows to 1024.
        int bodyCount = frameIndex <= 1 ? 1 : (frameIndex == 2 ? 298 : 598);
        Matrix4x4[] body = skinnedRotated ? RotateBodyMatrices : BindBodyMatrices;
        bodySlice = new ReadOnlyMemory<Matrix4x4>(body, 0, bodyCount);
        Matrix4x4[] cut = skinnedRotated ? RotateCutoutMatrices : BindCutoutMatrices;
        cutoutSlice = new ReadOnlyMemory<Matrix4x4>(cut, 0, 1);
    }

    internal void CollectSkinned(ViewportFrame frame, Scene scene, List<ForwardPbrSkinnedDraw> list)
    {
        if (currentSkinnedScene.Length == 0) return;
        if (currentSkinnedScene == "SkinnedAlpha")
        {
            list.Add(new ForwardPbrSkinnedDraw(null, SkinnedQuad, Matrix4x4.Identity, SkinCutoutMat, cutoutSlice));
            return;
        }
        list.Add(new ForwardPbrSkinnedDraw(null, SkinnedQuad, Matrix4x4.Identity, SkinBodyMat, bodySlice));
        list.Add(new ForwardPbrSkinnedDraw(null, SkinnedQuad, Matrix4x4.Identity, SkinCutoutMat, cutoutSlice));
        list.Add(new ForwardPbrSkinnedDraw("#fallback", EmptySkinQuad, FallbackModel, SkinFallbackMat, ReadOnlyMemory<Matrix4x4>.Empty));
    }

    private void PrintSkinnedOracle(ViewportFrame frame, string sceneName)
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

        Vector3 lightDir = ForwardPbrMath.GetLightDirection(new Transform
        {
            Rotation = SceneValues.Vec(-0.9f, -0.45f, 0f),
            Scale = SceneValues.Vec(1f, 1f, 1f),
        });
        (int X, int Y) lit = Project(LitGroundWorld, vp, frame.Width, frame.Height);

        Matrix4x4 cutPose = skinnedRotated ? RotateCutoutMatrices[0] : BindCutoutMatrices[0];
        Vector3 cutCenterW = Vector3.Transform(new Vector3(0f, 0f, 0f), cutPose);
        Vector3 cutBorderW = Vector3.Transform(new Vector3(-0.36f, 0f, 0f), cutPose);
        Vector3 cutHoleG = cutCenterW + lightDir * (cutCenterW.Y / -lightDir.Y);
        Vector3 cutBorderG = cutBorderW + lightDir * (cutBorderW.Y / -lightDir.Y);
        (int X, int Y) cutHole = Project(cutHoleG, vp, frame.Width, frame.Height);
        (int X, int Y) cutBorder = Project(cutBorderG, vp, frame.Width, frame.Height);
        (int X, int Y) cutCenterP = Project(cutCenterW, vp, frame.Width, frame.Height);

        (int X, int Y) bodyP = (0, 0);
        int bodyR = 0;
        (int X, int Y) bodyShadow = (0, 0);
        (int X, int Y) fallbackP = (0, 0);
        if (sceneName != "SkinnedAlpha")
        {
            Matrix4x4 bodyPose = skinnedRotated ? RotateBodyMatrices[0] : BindBodyMatrices[0];
            Vector3 bodyCenter = Vector3.Transform(new Vector3(0f, 0f, 0f), bodyPose);
            Vector3 bodyShadowW = bodyCenter + lightDir * (bodyCenter.Y / -lightDir.Y);
            bodyP = Project(bodyCenter, vp, frame.Width, frame.Height);
            bodyR = PixelRadius(bodyCenter, 0.8f, vp, frame.Height);
            bodyShadow = Project(bodyShadowW, vp, frame.Width, frame.Height);
            fallbackP = Project(new Vector3(3.6f, 1.45f, 0.4f), vp, frame.Width, frame.Height);
        }
        Console.WriteLine(
            $"PBR_SKINNED scene={sceneName} body=({bodyP.X},{bodyP.Y},{bodyR}) shadow=({bodyShadow.X},{bodyShadow.Y}) " +
            $"fallback=({fallbackP.X},{fallbackP.Y}) cutHole=({cutHole.X},{cutHole.Y}) cutBorder=({cutBorder.X},{cutBorder.Y}) " +
            $"cutCenter=({cutCenterP.X},{cutCenterP.Y}) lit=({lit.X},{lit.Y}) " +
            $"skinDraws={renderer.LastSkinnedDrawCount} uploadedMatrices={renderer.LastUploadedSkinMatrixCount} " +
            $"capacity={renderer.SkinMatrixBufferCapacity} extraSubmits={renderer.LastExtraUploadSubmissions} " +
            $"structAllocs={renderer.LastShaderStructAllocations} shadowEnabled={(renderer.LastShadowEnabled ? 1 : 0)} " +
            $"shadowCasters={renderer.LastShadowCasterCount} draws={renderer.LastDrawCount} frame={frameIndex} size={frame.Width}x{frame.Height}");
        Console.Out.Flush();
    }

    public bool Render(ViewportFrame frame)
    {
        frameIndex++;
        Scene scene = frame.GetSceneSnapshot();
        string sceneName = scene != null ? (scene.Name ?? string.Empty) : string.Empty;
        bool skinnedScene = sceneName == "SkinnedBind" || sceneName == "SkinnedRotate" || sceneName == "SkinnedAlpha";
        currentSkinnedScene = skinnedScene ? sceneName : string.Empty;
        if (skinnedScene) PrepareSkinned(sceneName);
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
            if (skinnedScene) PrintSkinnedOracle(frame, sceneName);
            // RENDER-03 oracle for MultiLight, SkyIbl, and HdrBloom/Exposure scenes.
            (int X, int Y) mlRed = Project(new Vector3(-2.6f, 0f, 0.5f), vp, frame.Width, frame.Height);
            (int X, int Y) mlBlue = Project(new Vector3(2.6f, 0f, 0.5f), vp, frame.Width, frame.Height);
            (int X, int Y) mlDark = Project(new Vector3(0f, 0f, -2.6f), vp, frame.Width, frame.Height);
            (int X, int Y) centerSphere = Project(new Vector3(0f, 1.5f, 0.5f), vp, frame.Width, frame.Height);
            int centerSphereR = PixelRadius(new Vector3(0f, 1.5f, 0.5f), 0.75f, vp, frame.Height);
            Console.WriteLine(
                $"PBR_HDR scene={sceneName} mlRed=({mlRed.X},{mlRed.Y}) mlBlue=({mlBlue.X},{mlBlue.Y}) " +
                $"mlDark=({mlDark.X},{mlDark.Y}) sphere=({centerSphere.X},{centerSphere.Y},{centerSphereR}) " +
                $"localLights={renderer.LastLocalLightCount} sky={(renderer.LastSkyRendered ? 1 : 0)} " +
                $"bloom={(renderer.LastBloomActive ? 1 : 0)} extraSubmits={renderer.LastExtraUploadSubmissions} " +
                $"structAllocs={renderer.LastShaderStructAllocations} draws={renderer.LastDrawCount} " +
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


def parse_skinned(line: str) -> dict[str, object]:
    result: dict[str, object] = {"scene": line.split("scene=")[1].split()[0]}
    for tag in ("body", "shadow", "fallback", "cutHole", "cutBorder", "cutCenter", "lit"):
        token = line.split(f"{tag}=(")[1].split(")")[0]
        result[tag] = tuple(int(v) for v in token.split(","))
    for key in ("skinDraws", "uploadedMatrices", "capacity", "extraSubmits", "structAllocs",
                "shadowEnabled", "shadowCasters", "draws", "frame"):
        result[key] = int(line.split(f"{key}=")[1].split()[0])
    return result


def mean_abs_rgb_diff(rgba_a: bytes, rgba_b: bytes) -> float:
    assert len(rgba_a) == len(rgba_b), "images must have identical pixel counts"
    total = 0
    count = 0
    for off in range(0, len(rgba_a), 4):
        total += (
            abs(rgba_a[off] - rgba_b[off])
            + abs(rgba_a[off + 1] - rgba_b[off + 1])
            + abs(rgba_a[off + 2] - rgba_b[off + 2])
        )
        count += 3
    return total / max(1, count)


def region_mean_abs_diff(rgba_a: bytes, rgba_b: bytes, w: int, h: int, cx: int, cy: int, radius: int) -> float:
    total = 0
    count = 0
    for py in range(max(0, cy - radius), min(h, cy + radius + 1)):
        row = py * w * 4
        for px in range(max(0, cx - radius), min(w, cx + radius + 1)):
            off = row + px * 4
            total += (
                abs(rgba_a[off] - rgba_b[off])
                + abs(rgba_a[off + 1] - rgba_b[off + 1])
                + abs(rgba_a[off + 2] - rgba_b[off + 2])
            )
            count += 3
    assert count > 0, f"region around ({cx},{cy}) outside {w}x{h}"
    return total / count


def dark_centroid(rgba: bytes, w: int, h: int, cx: int, cy: int, radius: int, threshold: float) -> tuple[float, float, int] | None:
    sx = sy = 0.0
    cnt = 0
    for py in range(max(0, cy - radius), min(h, cy + radius + 1)):
        for px in range(max(0, cx - radius), min(w, cx + radius + 1)):
            off = (py * w + px) * 4
            if luma((rgba[off], rgba[off + 1], rgba[off + 2])) < threshold:
                sx += px
                sy += py
                cnt += 1
    if cnt == 0:
        return None
    return sx / cnt, sy / cnt, cnt


def verify_skinned_pose_pair(bind_shot: Path, bind_oracle: dict[str, object],
                             rotate_shot: Path, rotate_oracle: dict[str, object], backend: str) -> str:
    w, h, bind_rgba = read_png_rgba(bind_shot)
    w2, h2, rot_rgba = read_png_rgba(rotate_shot)
    assert (w, h) == (w2, h2), f"[{backend}:skinned] bind/rotate screenshot size mismatch"

    for tag, rgba in (("bind", bind_rgba), ("rotate", rot_rgba)):
        r_bg, g_bg, b_bg = sample_region_rgb(rgba, w, h, 8, 8)
        assert r_bg < 50 and g_bg < 50 and b_bg < 110 and b_bg > r_bg + 4, (
            f"[{backend}:skinned:{tag}] background expected dark blue clear, got RGB=({r_bg:.1f},{g_bg:.1f},{b_bg:.1f})"
        )

    def lit_luma(rgba: bytes, oracle: dict[str, object]) -> float:
        lx, ly = oracle["lit"]
        return luma(sample_region_rgb(rgba, w, h, lx, ly, 3))

    bind_lit = lit_luma(bind_rgba, bind_oracle)
    rot_lit = lit_luma(rot_rgba, rotate_oracle)
    assert bind_lit > 90.0 and rot_lit > 90.0, (
        f"[{backend}:skinned] lit ground reference too dark: bind={bind_lit:.1f} rotate={rot_lit:.1f}"
    )

    # Skinned PBR body: textured albedo (blue-ish) + normal/MR textures sampled through the skinned param block.
    def body_center_rgb(rgba: bytes, oracle: dict[str, object]) -> tuple[float, float, float]:
        bx, by, br = oracle["body"]
        return sample_region_rgb(rgba, w, h, bx, by, max(2, min(6, int(br) // 8)))

    bind_body = body_center_rgb(bind_rgba, bind_oracle)
    rot_body = body_center_rgb(rot_rgba, rotate_oracle)
    for tag, rgb in (("bind", bind_body), ("rotate", rot_body)):
        r, g, b = rgb
        assert b > r + 20.0 and b > 60.0 and luma(rgb) > 35.0, (
            f"[{backend}:skinned:{tag}] skinned body expected blue-ish textured PBR pixel, got RGB=({r:.1f},{g:.1f},{b:.1f})"
        )

    # Empty-matrix + empty-SkinStream fallback quad renders with synthesized identity skin stream.
    for tag, rgba, oracle in (("bind", bind_rgba, bind_oracle), ("rotate", rot_rgba, rotate_oracle)):
        fx, fy = oracle["fallback"]
        fr, fg, fb = sample_region_rgb(rgba, w, h, fx, fy, 3)
        assert fr > 70.0 and fg > 60.0 and fr > fb + 25.0 and fg > fb + 15.0, (
            f"[{backend}:skinned:{tag}] empty-skin fallback quad expected yellow-ish pixel, got RGB=({fr:.1f},{fg:.1f},{fb:.1f})"
        )

    # Bind vs rotated pose: body pixels change strongly at the bind body probe.
    bbx, bby, bbr = bind_oracle["body"]
    rbx, rby, rbr = rotate_oracle["body"]
    bind_body_change = region_mean_abs_diff(bind_rgba, rot_rgba, w, h, bbx, bby, max(12, int(bbr)))
    rot_body_change = region_mean_abs_diff(bind_rgba, rot_rgba, w, h, rbx, rby, max(12, int(rbr)))
    bind_at_rot = sample_region_rgb(bind_rgba, w, h, rbx, rby, 4)
    rot_at_bind = sample_region_rgb(rot_rgba, w, h, bbx, bby, 4)
    assert bind_body_change > 25.0 and rot_body_change > 25.0, (
        f"[{backend}:skinned] skinned body pose change not visible: bindRegionDiff={bind_body_change:.1f} "
        f"rotRegionDiff={rot_body_change:.1f} bindBody={bind_body} rotAtBind={rot_at_bind} "
        f"rotBody={rot_body} bindAtRot={bind_at_rot} bBox=({bbx},{bby},{bbr}) rBox=({rbx},{rby},{rbr})"
    )

    # Dynamic main-light shadow: dark at the current pose's body shadow probe, lit at the other pose's probe,
    # and dark-pixel centroid inside the shadow region shifts with the skeleton pose.
    bind_shadow_pt = tuple(bind_oracle["shadow"])
    rot_shadow_pt = tuple(rotate_oracle["shadow"])
    assert math.dist(bind_shadow_pt, rot_shadow_pt) > 40.0, (
        f"[{backend}:skinned] expected body shadow probes to move with pose: bind={bind_shadow_pt} rotate={rot_shadow_pt}"
    )
    bind_at_bind = luma(sample_region_rgb(bind_rgba, w, h, bind_shadow_pt[0], bind_shadow_pt[1], 2))
    bind_at_rot = luma(sample_region_rgb(bind_rgba, w, h, rot_shadow_pt[0], rot_shadow_pt[1], 2))
    rot_at_bind = luma(sample_region_rgb(rot_rgba, w, h, bind_shadow_pt[0], bind_shadow_pt[1], 2))
    rot_at_rot = luma(sample_region_rgb(rot_rgba, w, h, rot_shadow_pt[0], rot_shadow_pt[1], 2))
    assert bind_at_bind < bind_lit * 0.72 and rot_at_rot < rot_lit * 0.72, (
        f"[{backend}:skinned] body shadow probes not dark: bindAtBind={bind_at_bind:.1f}/{bind_lit:.1f} rotAtRot={rot_at_rot:.1f}/{rot_lit:.1f}"
    )
    assert bind_at_rot > rot_at_rot + 25.0, (
        f"[{backend}:skinned] rotate shadow probe unexpectedly dark in bind pose: bindAtRot={bind_at_rot:.1f} rotAtRot={rot_at_rot:.1f}"
    )
    assert rot_at_bind > bind_at_bind + 25.0, (
        f"[{backend}:skinned] bind shadow probe still dark in rotate pose: rotAtBind={rot_at_bind:.1f} bindAtBind={bind_at_bind:.1f}"
    )
    bind_centroid = dark_centroid(bind_rgba, w, h, bind_shadow_pt[0], bind_shadow_pt[1], 55, min(105.0, bind_lit * 0.72))
    rot_centroid = dark_centroid(rot_rgba, w, h, rot_shadow_pt[0], rot_shadow_pt[1], 55, min(105.0, rot_lit * 0.72))
    assert bind_centroid is not None and bind_centroid[2] >= 80 and rot_centroid is not None and rot_centroid[2] >= 80, (
        f"[{backend}:skinned] not enough dark shadow pixels around body shadow probes: bind={bind_centroid} rotate={rot_centroid}"
    )
    centroid_shift = math.dist(bind_centroid[:2], rot_centroid[:2])
    assert centroid_shift > 30.0, (
        f"[{backend}:skinned] dynamic shadow centroid did not move enough: shift={centroid_shift:.1f}px "
        f"bindCentroid=({bind_centroid[0]:.1f},{bind_centroid[1]:.1f}) rotCentroid=({rot_centroid[0]:.1f},{rot_centroid[1]:.1f})"
    )

    # AlphaTest skinned cutout: hole ground lit, border ground shadowed, forward hole discarded; both move with pose.
    for tag, rgba, oracle in (("bind", bind_rgba, bind_oracle), ("rotate", rot_rgba, rotate_oracle)):
        hx, hy = oracle["cutHole"]
        bx, by = oracle["cutBorder"]
        cxp, cyp = oracle["cutCenter"]
        hole_l = luma(sample_region_rgb(rgba, w, h, hx, hy, 2))
        border_l = luma(sample_region_rgb(rgba, w, h, bx, by, 2))
        assert border_l < 90.0 and hole_l > border_l + 30.0, (
            f"[{backend}:skinned:{tag}] AlphaTest skinned shadow cutout failed: "
            f"hole={hole_l:.1f} border={border_l:.1f} holePos=({hx},{hy}) borderPos=({bx},{by})"
        )
        cr, cg, cb = sample_region_rgb(rgba, w, h, cxp, cyp, 2)
        assert cr - cb < 45.0, (
            f"[{backend}:skinned:{tag}] AlphaTest forward discard failed at skinned cutout center: RGB=({cr:.1f},{cg:.1f},{cb:.1f})"
        )
    cut_probe_shift = math.dist(tuple(bind_oracle["cutBorder"]), tuple(rotate_oracle["cutBorder"]))
    assert cut_probe_shift > 15.0, (
        f"[{backend}:skinned] AlphaTest cutout shadow probes did not move with pose: shift={cut_probe_shift:.1f}px"
    )
    bind_cut_border = tuple(bind_oracle["cutBorder"])
    rot_cut_border = tuple(rotate_oracle["cutBorder"])
    cut_shadow_change = max(
        region_mean_abs_diff(bind_rgba, rot_rgba, w, h, bind_cut_border[0], bind_cut_border[1], 16),
        region_mean_abs_diff(bind_rgba, rot_rgba, w, h, rot_cut_border[0], rot_cut_border[1], 16),
    )
    assert cut_shadow_change > 8.0, (
        f"[{backend}:skinned] AlphaTest skinned cutout shadow pixels did not change with pose: diff={cut_shadow_change:.1f}"
    )
    return (
        f"bodyDiff={bind_body_change:.0f}/{rot_body_change:.0f} shadowShift={centroid_shift:.0f}px "
        f"bindShadowLuma={bind_at_bind:.0f} rotShadowLuma={rot_at_rot:.0f} cutProbeShift={cut_probe_shift:.0f}px "
        f"cutShadowDiff={cut_shadow_change:.0f}"
    )


def verify_skinned_alpha_png(png_path: Path, oracle: dict[str, object], backend: str) -> str:
    w, h, rgba = read_png_rgba(png_path)
    r_bg, g_bg, b_bg = sample_region_rgb(rgba, w, h, 8, 8)
    assert r_bg < 50 and g_bg < 50 and b_bg < 110 and b_bg > r_bg + 4, (
        f"[{backend}:skinnedalpha] background expected dark blue clear, got RGB=({r_bg:.1f},{g_bg:.1f},{b_bg:.1f})"
    )
    lx, ly = oracle["lit"]
    lit_l = luma(sample_region_rgb(rgba, w, h, lx, ly, 3))
    hx, hy = oracle["cutHole"]
    bx, by = oracle["cutBorder"]
    cxp, cyp = oracle["cutCenter"]
    hole_l = luma(sample_region_rgb(rgba, w, h, hx, hy, 2))
    border_l = luma(sample_region_rgb(rgba, w, h, bx, by, 2))
    assert lit_l > 90.0, f"[{backend}:skinnedalpha] lit ground too dark: {lit_l:.1f}"
    assert border_l < 90.0 and hole_l > border_l + 30.0, (
        f"[{backend}:skinnedalpha] skinned-only caster AlphaTest cutout shadow failed: "
        f"hole={hole_l:.1f} border={border_l:.1f} holePos=({hx},{hy}) borderPos=({bx},{by})"
    )
    cr, cg, cb = sample_region_rgb(rgba, w, h, cxp, cyp, 2)
    assert cr - cb < 45.0, (
        f"[{backend}:skinnedalpha] AlphaTest forward discard failed at cutout center: RGB=({cr:.1f},{cg:.1f},{cb:.1f})"
    )
    return f"holeGround={hole_l:.0f} borderShadow={border_l:.0f} lit={lit_l:.0f}"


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
        for shader in ("ForwardPbr.slang", "ShadowDepth.slang", "PbrCommon.hslang",
                       "ForwardPbrSkinned.slang", "ShadowDepthSkinned.slang",
                       "SkyAtmosphere.slang", "BloomFilter.slang", "PostProcessToneMap.slang", "DebugLines.slang"):
            assert (rendering_sdk / "resources" / "Shaders" / shader).is_file(), f"SDK missing Rendering shader {shader}"
        print("[RENDER-01/02/03] 1/12 SDK staged with Rendering package + static/skinned/HDR shaders", flush=True)

        # 2. Create external 3D project with Math3D,Rendering and author programmatic assets.
        proj_dir = tmp_root / "PbrDemo"
        run([
            sys.executable, "-B", str(sdk_dir / "tools" / "cascaded_project.py"),
            "new", str(proj_dir), "--name", "PbrDemo", "--template", "3d",
            "--packages", "Math3D,Rendering", "--engine-sdk", str(sdk_dir),
        ], REPO_ROOT)
        for shader in ("ForwardPbr.slang", "ShadowDepth.slang", "PbrCommon.hslang",
                       "ForwardPbrSkinned.slang", "ShadowDepthSkinned.slang",
                       "SkyAtmosphere.slang", "BloomFilter.slang", "PostProcessToneMap.slang", "DebugLines.slang"):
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
        # RENDER-02 skinned PBR fixture textures: neutral tangent-space normal + blue-ish albedo.
        write_png_rgba(tex_src / "FlatNormal.png", 2, 2, bytes([128, 128, 255, 255]) * 4)
        write_png_rgba(tex_src / "SkinAlbedo.png", 2, 2, bytes([60, 140, 255, 255]) * 4)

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
        flat_normal_entry = find_manifest_product(entries, "Textures/FlatNormal.png", ".tex")
        skin_albedo_entry = find_manifest_product(entries, "Textures/SkinAlbedo.png", ".tex")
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
        # RENDER-02 skinned PBR materials (path-only AssetRefs resolved from the scene content root).
        write_material(mats_dir / "SkinBody.mat", str(uuid.uuid4()), [1.0, 1.0, 1.0, 1.0], 0.0, 0.6,
                       cast_shadows=True, receive_shadows=True,
                       base_texture={"guid": skin_albedo_entry["assetGuid"], "path": skin_albedo_entry["productPath"]},
                       normal_texture={"guid": flat_normal_entry["assetGuid"], "path": flat_normal_entry["productPath"]},
                       metallic_roughness_texture={"guid": mr_rough_entry["assetGuid"], "path": mr_rough_entry["productPath"]})
        write_material(mats_dir / "SkinFallback.mat", str(uuid.uuid4()), [0.9, 0.75, 0.15, 1.0], 0.1, 0.7,
                       cast_shadows=False, receive_shadows=False, base_texture=None)
        write_material(mats_dir / "SkinCutout.mat", str(uuid.uuid4()), [1.0, 1.0, 1.0, 1.0], 0.0, 0.9,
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

        # RENDER-02 skinned PBR scenes (the pipeline submits pure-data ForwardPbrSkinnedDraw records:
        # skinned PBR body with textures, empty-skin fallback quad, AlphaTest cutout caster).
        def write_skinned_scene(scene_name: str, index_base: int) -> None:
            doc = {
                "formatVersion": 5,
                "assetGuid": str(uuid.uuid4()),
                "scene": {
                    "name": scene_name,
                    "entities": [
                        entity(index_base, "Sun", [0.0, 3.0, 0.0], list(LIGHT_ROTATION), [1.0, 1.0, 1.0],
                               None, None, components=sun_components),
                        entity(index_base + 1, "Ground", [0.0, 0.0, 0.0], [-math.pi / 2.0, 0.0, 0.0], [9.0, 6.0, 1.0],
                               quad_entry, "Ground"),
                    ],
                },
            }
            (proj_dir / "CAAssets" / "Scenes" / f"{scene_name}.scene").write_text(
                json.dumps(doc, indent=2), encoding="utf-8")

        write_skinned_scene("SkinnedBind", 30)
        write_skinned_scene("SkinnedRotate", 40)
        write_skinned_scene("SkinnedAlpha", 50)

        # RENDER-03 scenes: MultiLight (Point + Spot), SkyIbl (Procedural Sky + Mirror Metal IBL),
        # HdrBloomOff / HdrBloomOn / HdrHighExposure (RGBA16F HDR Exposure + Bloom vs 0-pass bypass).
        dark_sun = [{
            "type": "cascaded.rendering.directional_light",
            "version": 1,
            "data": {
                "Color": [1.0, 1.0, 1.0], "Intensity": 0.0,
                "AmbientColor": [0.0, 0.0, 0.0], "AmbientIntensity": 0.0,
                "CastShadows": False, "ShadowOrthoExtent": 8.0,
                "ShadowDepthBias": 0.0015, "ShadowNormalBias": 0.02,
            },
        }]
        multilight_doc = {
            "formatVersion": 5,
            "assetGuid": str(uuid.uuid4()),
            "scene": {
                "name": "MultiLight",
                "entities": [
                    entity(60, "DarkSun", [0.0, 3.0, 0.0], list(LIGHT_ROTATION), [1.0, 1.0, 1.0], None, None, components=dark_sun),
                    entity(61, "Ground", [0.0, 0.0, 0.0], [-math.pi / 2.0, 0.0, 0.0], [10.0, 8.0, 1.0], quad_entry, "Ground"),
                    entity(62, "RedPoint", [-2.6, 0.9, 0.5], [0.0, 0.0, 0.0], [1.0, 1.0, 1.0], None, None, components=[{
                        "type": "cascaded.rendering.point_light", "version": 1,
                        "data": {"Color": [1.0, 0.08, 0.05], "Intensity": 14.0, "Range": 3.2, "Enabled": True},
                    }]),
                    entity(63, "BlueSpot", [2.6, 2.0, 0.5], [-math.pi / 2.0, 0.0, 0.0], [1.0, 1.0, 1.0], None, None, components=[{
                        "type": "cascaded.rendering.spot_light", "version": 1,
                        "data": {"Color": [0.08, 0.25, 1.0], "Intensity": 26.0, "Range": 5.0,
                                 "InnerConeDegrees": 16.0, "OuterConeDegrees": 28.0, "Enabled": True},
                    }]),
                ],
            },
        }
        (proj_dir / "CAAssets" / "Scenes" / "MultiLight.scene").write_text(
            json.dumps(multilight_doc, indent=2), encoding="utf-8")

        sky_ibl_doc = {
            "formatVersion": 5,
            "assetGuid": str(uuid.uuid4()),
            "scene": {
                "name": "SkyIbl",
                "entities": [
                    entity(70, "DimSunAndSky", [0.0, 3.0, 0.0], list(LIGHT_ROTATION), [1.0, 1.0, 1.0], None, None, components=[
                        {
                            "type": "cascaded.rendering.directional_light", "version": 1,
                            "data": {
                                "Color": [1.0, 0.95, 0.85], "Intensity": 0.1,
                                "AmbientColor": [0.0, 0.0, 0.0], "AmbientIntensity": 0.0,
                                "CastShadows": False, "ShadowOrthoExtent": 8.0,
                                "ShadowDepthBias": 0.0015, "ShadowNormalBias": 0.02,
                            },
                        },
                        {
                            "type": "cascaded.rendering.environment_lighting", "version": 1,
                            "data": {
                                "SkyZenithColor": [0.10, 0.28, 0.72],
                                "SkyHorizonColor": [0.65, 0.78, 0.95],
                                "GroundColor": [0.18, 0.14, 0.10],
                                "EnvironmentIntensity": 1.35,
                                "SunDiskSize": 0.03,
                                "RenderSky": True,
                                "Exposure": 1.0,
                                "BloomThreshold": 1.25,
                                "BloomIntensity": 0.0,
                            },
                        },
                    ]),
                    entity(71, "MirrorSphere", [0.0, 1.5, 0.5], [0.0, 0.0, 0.0], [1.6, 1.6, 1.6], sphere_entry, "Metal"),
                ],
            },
        }
        (proj_dir / "CAAssets" / "Scenes" / "SkyIbl.scene").write_text(
            json.dumps(sky_ibl_doc, indent=2), encoding="utf-8")

        def write_hdr_scene(scene_name: str, base_id: int, exposure: float, bloom_intensity: float) -> None:
            doc = {
                "formatVersion": 5,
                "assetGuid": str(uuid.uuid4()),
                "scene": {
                    "name": scene_name,
                    "entities": [
                        entity(base_id, "BrightSunAndEnv", [0.0, 3.0, 0.0], [-0.45, 0.0, 0.0], [1.0, 1.0, 1.0], None, None, components=[
                            {
                                "type": "cascaded.rendering.directional_light", "version": 1,
                                "data": {
                                    "Color": [1.0, 0.95, 0.9], "Intensity": 12.0,
                                    "AmbientColor": [0.02, 0.02, 0.02], "AmbientIntensity": 1.0,
                                    "CastShadows": False, "ShadowOrthoExtent": 8.0,
                                    "ShadowDepthBias": 0.0015, "ShadowNormalBias": 0.02,
                                },
                            },
                            {
                                "type": "cascaded.rendering.environment_lighting", "version": 1,
                                "data": {
                                    "SkyZenithColor": [0.0, 0.0, 0.0],
                                    "SkyHorizonColor": [0.0, 0.0, 0.0],
                                    "GroundColor": [0.0, 0.0, 0.0],
                                    "EnvironmentIntensity": 0.0,
                                    "SunDiskSize": 0.02,
                                    "RenderSky": False,
                                    "Exposure": exposure,
                                    "BloomThreshold": 0.85,
                                    "BloomIntensity": bloom_intensity,
                                },
                            },
                        ]),
                        entity(base_id + 1, "BrightQuad", [0.0, 1.5, 0.5], [0.0, 0.0, 0.0], [1.5, 1.5, 1.0], quad_entry, "Rough"),
                    ],
                },
            }
            (proj_dir / "CAAssets" / "Scenes" / f"{scene_name}.scene").write_text(
                json.dumps(doc, indent=2), encoding="utf-8")

        write_hdr_scene("HdrBloomOff", 80, 1.0, 0.0)
        write_hdr_scene("HdrBloomOn", 85, 1.0, 0.85)
        write_hdr_scene("HdrLowExposure", 90, 0.25, 0.0)
        write_hdr_scene("HdrHighExposure", 95, 2.2, 0.0)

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
        print("[RENDER-01/02] 2/9 ForwardPbr/ShadowDepth (+Skinned) shaders compiled cleanly on Vulkan SPIR-V & D3D12 DXIL", flush=True)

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
        # PKG-03: Rendering export must never pull in Cascaded.Animation.dll.
        assert not any(p.name.lower() == "cascaded.animation.dll" for p in export_dir.rglob("*.dll")), (
            "Cascaded.Animation.dll leaked into Rendering-only export"
        )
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
        assert not list(export_2d.rglob("*Animation*")), "Cascaded.Animation leaked into clean 2D export"
        print("[RENDER-01] 4/6 Standalone export pruning (.scene->.mat->.tex) & PKG-03 2D purity PASS", flush=True)

        # 5. Dual-backend (Vulkan & D3D12) GPU pixel oracle, steady-state metrics, validation layer & background input.
        clean_env = {k: v for k, v in os.environ.items() if not k.upper().startswith("CASCADED_")}
        skinned_shots: dict[str, dict[str, Path]] = {}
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

            # 8. RENDER-02 skinned PBR: bind vs rotated pose body/shadow/AlphaTest cutout, 2x matrix growth
            #    (frame1 256/3 -> frame2 512/300 -> frame3+ 1024/600) and empty-skin fallback.
            skinned_runs: dict[str, tuple[Path, dict[str, object], list[dict[str, object]]]] = {}
            for scene_name in ("SkinnedBind", "SkinnedRotate"):
                sk_shot = tmp_root / f"pbr_{scene_name.lower()}_{backend}.png"
                sk_res = run([
                    str(bin_dir / "CascadedPlayer.exe"),
                    "--project", str(proj_dir),
                    "--scene", f"Scenes/{scene_name}.scene",
                    "--assembly", str(dev_assembly),
                    "--backend", backend,
                    "--headless", "6",
                    "--screenshot", str(sk_shot),
                ], proj_dir, env=clean_env, timeout=120)
                sk_text = sk_res.stdout + "\n" + sk_res.stderr
                assert_no_validation_errors(sk_text, backend, scene_name.lower())
                sk_lines = [ln.strip() for ln in sk_text.splitlines() if "PBR_SKINNED" in ln]
                assert sk_lines, f"[{backend}:{scene_name}] Missing PBR_SKINNED output:\n{sk_text}"
                sk_oracles = [parse_skinned(ln) for ln in sk_lines]
                by_frame = {int(o["frame"]): o for o in sk_oracles}
                final_o = sk_oracles[-1]
                assert final_o["scene"] == scene_name, (
                    f"[{backend}:{scene_name}] wrong PBR_SKINNED scene tag: {sk_lines[-1]}"
                )
                assert 1 in by_frame and 2 in by_frame and int(final_o["frame"]) >= 3, (
                    f"[{backend}:{scene_name}] expected frames 1,2,>=3, got {[o['frame'] for o in sk_oracles]}"
                )
                f1, f2 = by_frame[1], by_frame[2]
                assert (f1["capacity"], f1["uploadedMatrices"]) == (256, 3), (
                    f"[{backend}:{scene_name}] frame1 expected capacity=256 uploadedMatrices=3: {sk_lines[0]}"
                )
                assert (f2["capacity"], f2["uploadedMatrices"]) == (512, 300), (
                    f"[{backend}:{scene_name}] frame2 expected capacity=512 uploadedMatrices=300: {f2}"
                )
                assert (final_o["capacity"], final_o["uploadedMatrices"]) == (1024, 600), (
                    f"[{backend}:{scene_name}] steady state expected capacity=1024 uploadedMatrices=600: {sk_lines[-1]}"
                )
                assert final_o["skinDraws"] == 3 and final_o["draws"] == 1 and final_o["shadowCasters"] == 2 and final_o["shadowEnabled"] == 1, (
                    f"[{backend}:{scene_name}] unexpected skinned/static/shadow counts: {sk_lines[-1]}"
                )
                assert final_o["extraSubmits"] == 0 and final_o["structAllocs"] == 0, (
                    f"[{backend}:{scene_name}] steady-state metrics regressed: {sk_lines[-1]}"
                )
                skinned_runs[scene_name] = (sk_shot, final_o, sk_oracles)
            skinned_shots.setdefault(backend, {})
            skinned_shots[backend]["SkinnedBind"] = skinned_runs["SkinnedBind"][0]
            skinned_shots[backend]["SkinnedRotate"] = skinned_runs["SkinnedRotate"][0]
            sk_summary = verify_skinned_pose_pair(
                skinned_runs["SkinnedBind"][0], skinned_runs["SkinnedBind"][1],
                skinned_runs["SkinnedRotate"][0], skinned_runs["SkinnedRotate"][1], backend,
            )
            print(f"[RENDER-01/02] 8/9 [{backend}] skinned PBR bind->rotate pose + dynamic shadow + 256->512->1024 matrix growth PASS: {sk_summary}", flush=True)

            # 9. SkinnedAlpha: skinned-only shadow caster enables the pass, AlphaTest cutout clips skinned shadow depth.
            alpha_shot = tmp_root / f"pbr_skinnedalpha_{backend}.png"
            alpha_res = run([
                str(bin_dir / "CascadedPlayer.exe"),
                "--project", str(proj_dir),
                "--scene", "Scenes/SkinnedAlpha.scene",
                "--assembly", str(dev_assembly),
                "--backend", backend,
                "--headless", "6",
                "--screenshot", str(alpha_shot),
            ], proj_dir, env=clean_env, timeout=120)
            alpha_text = alpha_res.stdout + "\n" + alpha_res.stderr
            assert_no_validation_errors(alpha_text, backend, "skinnedalpha")
            alpha_lines = [ln.strip() for ln in alpha_text.splitlines() if "PBR_SKINNED" in ln]
            assert alpha_lines, f"[{backend}:SkinnedAlpha] Missing PBR_SKINNED output:\n{alpha_text}"
            alpha_oracle = parse_skinned(alpha_lines[-1])
            assert alpha_oracle["scene"] == "SkinnedAlpha", f"[{backend}:SkinnedAlpha] wrong scene tag: {alpha_lines[-1]}"
            assert alpha_oracle["frame"] >= 2, f"[{backend}:SkinnedAlpha] expected steady-state frame: {alpha_lines[-1]}"
            assert alpha_oracle["skinDraws"] == 1 and alpha_oracle["draws"] == 1 and alpha_oracle["shadowCasters"] == 1 and alpha_oracle["shadowEnabled"] == 1, (
                f"[{backend}:SkinnedAlpha] skinned-only caster must enable direct shadow pass: {alpha_lines[-1]}"
            )
            assert alpha_oracle["uploadedMatrices"] == 1 and alpha_oracle["capacity"] == 256 and alpha_oracle["extraSubmits"] == 0 and alpha_oracle["structAllocs"] == 0, (
                f"[{backend}:SkinnedAlpha] skinned metrics regressed: {alpha_lines[-1]}"
            )
            alpha_summary = verify_skinned_alpha_png(alpha_shot, alpha_oracle, backend)
            skinned_shots[backend]["SkinnedAlpha"] = alpha_shot
            print(f"[RENDER-01/02] 9/9 [{backend}] skinned-only caster shadow + AlphaTest skinned cutout PASS: {alpha_summary}", flush=True)

            # ---- RENDER-03 checks 10/12, 11/12, 12/12 ----
            def parse_hdr(line: str) -> dict:
                o: dict = {}
                m_s = re.search(r"scene=([A-Za-z0-9_]+)", line)
                if m_s:
                    o["scene"] = m_s.group(1)
                for k in ("mlRed", "mlBlue", "mlDark"):
                    m = re.search(rf"{k}=\((-?\d+),(-?\d+)\)", line)
                    if m:
                        o[k] = (int(m.group(1)), int(m.group(2)))
                m_sp = re.search(r"sphere=\((-?\d+),(-?\d+),(-?\d+)\)", line)
                if m_sp:
                    o["sphere"] = (int(m_sp.group(1)), int(m_sp.group(2)), int(m_sp.group(3)))
                for k in ("localLights", "sky", "bloom", "extraSubmits", "structAllocs", "draws", "frame"):
                    m = re.search(rf"{k}=(\d+)", line)
                    if m:
                        o[k] = int(m.group(1))
                return o

            def run_hdr_scene(scene_name: str) -> tuple[Path, dict]:
                shot = tmp_root / f"pbr_{scene_name.lower()}_{backend}.png"
                res = run([
                    str(bin_dir / "CascadedPlayer.exe"),
                    "--project", str(proj_dir),
                    "--scene", f"Scenes/{scene_name}.scene",
                    "--assembly", str(dev_assembly),
                    "--backend", backend,
                    "--headless", "6",
                    "--screenshot", str(shot),
                ], proj_dir, env=clean_env, timeout=120)
                text = res.stdout + "\n" + res.stderr
                assert_no_validation_errors(text, backend, scene_name.lower())
                lines = [ln.strip() for ln in text.splitlines() if "PBR_HDR " in ln]
                assert lines, f"[{backend}:{scene_name}] Missing PBR_HDR output:\n{text}"
                oracle = parse_hdr(lines[-1])
                assert oracle.get("scene") == scene_name and oracle.get("frame", 0) >= 2, f"[{backend}:{scene_name}] bad oracle: {lines[-1]}"
                assert oracle["extraSubmits"] == 0 and oracle["structAllocs"] == 0, (
                    f"[{backend}:{scene_name}] steady-state regressed: {lines[-1]}"
                )
                return shot, oracle

            # 10/12: PointLight (red) + SpotLight (blue) colored illumination & attenuation.
            ml_shot, ml_o = run_hdr_scene("MultiLight")
            assert ml_o["localLights"] == 2 and ml_o["sky"] == 0 and ml_o["bloom"] == 0, f"[{backend}:MultiLight] {ml_o}"
            mw, mh, mp = read_png_rgba(ml_shot)
            red_rgb = sample_region_rgb(mp, mw, mh, ml_o["mlRed"][0], ml_o["mlRed"][1], 8)
            blue_rgb = sample_region_rgb(mp, mw, mh, ml_o["mlBlue"][0], ml_o["mlBlue"][1], 8)
            dark_rgb = sample_region_rgb(mp, mw, mh, ml_o["mlDark"][0], ml_o["mlDark"][1], 8)
            assert red_rgb[0] > 140 and red_rgb[0] > red_rgb[1] + 80 and red_rgb[0] > red_rgb[2] + 80, (
                f"[{backend}:MultiLight] Red PointLight failed: {red_rgb}"
            )
            assert blue_rgb[2] > 130 and blue_rgb[2] > blue_rgb[0] + 70 and blue_rgb[2] > blue_rgb[1] + 40, (
                f"[{backend}:MultiLight] Blue SpotLight failed: {blue_rgb}"
            )
            assert luma(dark_rgb) < 25, f"[{backend}:MultiLight] Far dark region should be unlit: {dark_rgb}"
            skinned_shots[backend]["MultiLight"] = ml_shot
            print(f"[RENDER-03] 10/12 [{backend}] MultiLight Point+Spot PASS: red={tuple(int(v) for v in red_rgb)} blue={tuple(int(v) for v in blue_rgb)} darkLuma={luma(dark_rgb):.1f}", flush=True)

            # 11/12: Procedural Sky gradient + Mirror Metal IBL reflection (dim direct light).
            sky_shot, sky_o = run_hdr_scene("SkyIbl")
            assert sky_o["sky"] == 1 and sky_o["bloom"] == 0, f"[{backend}:SkyIbl] {sky_o}"
            sw, sh, sp = read_png_rgba(sky_shot)
            zenith_rgb = sample_region_rgb(sp, sw, sh, sw // 6, sh // 20, 6)
            horizon_rgb = sample_region_rgb(sp, sw, sh, sw // 6, int(sh * 0.28), 6)
            sx, sy, sr = sky_o["sphere"]
            metal_ibl_rgb = sample_region_rgb(sp, sw, sh, sx, sy, max(4, sr // 3))
            assert zenith_rgb[2] > zenith_rgb[0] + 35 and luma(horizon_rgb) > luma(zenith_rgb) + 12, (
                f"[{backend}:SkyIbl] Sky zenith->horizon gradient missing: zenith={zenith_rgb} horizon={horizon_rgb}"
            )
            assert luma(metal_ibl_rgb) > 85, (
                f"[{backend}:SkyIbl] Metallic sphere failed to reflect bright IBL sky under dim sun: {metal_ibl_rgb}"
            )
            skinned_shots[backend]["SkyIbl"] = sky_shot
            print(f"[RENDER-03] 11/12 [{backend}] Procedural Sky + Metal IBL PASS: zenith={tuple(int(v) for v in zenith_rgb)} horizon={tuple(int(v) for v in horizon_rgb)} metalIblLuma={luma(metal_ibl_rgb):.1f}", flush=True)

            # 12/12: HDR Exposure scaling + Bloom halo vs BloomIntensity=0 bypass (exact clear color preserved).
            boff_shot, boff_o = run_hdr_scene("HdrBloomOff")
            bon_shot, bon_o = run_hdr_scene("HdrBloomOn")
            elo_shot, elo_o = run_hdr_scene("HdrLowExposure")
            ehi_shot, ehi_o = run_hdr_scene("HdrHighExposure")
            assert boff_o["bloom"] == 0 and bon_o["bloom"] == 1 and elo_o["bloom"] == 0 and ehi_o["bloom"] == 0
            bw, bh, boff_p = read_png_rgba(boff_shot)
            _, _, bon_p = read_png_rgba(bon_shot)
            _, _, elo_p = read_png_rgba(elo_shot)
            _, _, ehi_p = read_png_rgba(ehi_shot)
            hx, hy, hr = boff_o["sphere"]
            # Sample 6 full-res px outside the bright quad right edge (hx + hr) inside the 12-px bloom halo.
            halo_x = min(bw - 12, hx + hr + 6)
            halo_off = luma(sample_region_rgb(boff_p, bw, bh, halo_x, hy, 2))
            halo_on = luma(sample_region_rgb(bon_p, bw, bh, halo_x, hy, 2))
            # Far corner dark background must preserve exact legacy ClearColor (0.02,0.03,0.08 -> ~5,8,20) when bloom=0.
            corner_off = sample_region_rgb(boff_p, bw, bh, 24, 24, 6)
            assert abs(corner_off[0] - 5) <= 2 and abs(corner_off[1] - 8) <= 2 and abs(corner_off[2] - 20) <= 2, (
                f"[{backend}:HdrBloomOff] Legacy ClearColor drifted through ToneMap: {corner_off}"
            )
            assert halo_on > halo_off + 15.0, (
                f"[{backend}:HdrBloom] Bloom halo did not spread outside bright sphere: off={halo_off:.1f} on={halo_on:.1f}"
            )
            exp_lo = luma(sample_region_rgb(elo_p, bw, bh, hx, hy, max(4, hr // 3)))
            exp_hi = luma(sample_region_rgb(ehi_p, bw, bh, hx, hy, max(4, hr // 3)))
            assert exp_hi > exp_lo + 25.0, (
                f"[{backend}:HdrExposure] Higher exposure did not brighten HDR surface: low={exp_lo:.1f} high={exp_hi:.1f}"
            )
            skinned_shots[backend]["HdrBloomOn"] = bon_shot
            skinned_shots[backend]["HdrHighExposure"] = ehi_shot
            print(f"[RENDER-03] 12/12 [{backend}] HDR Exposure + Bloom PASS: clearBg={tuple(int(v) for v in corner_off)} haloOff={halo_off:.1f} haloOn={halo_on:.1f} expLo={exp_lo:.1f} expHi={exp_hi:.1f}", flush=True)

        # RENDER-02/03: Vulkan vs D3D12 pixel parity for all skinned + multi-light + sky/IBL + HDR/Bloom scenes.
        assert "vulkan" in skinned_shots and "d3d12" in skinned_shots, "missing backend screenshots"
        backend_diffs: list[str] = []
        for scene_name in ("SkinnedBind", "SkinnedRotate", "SkinnedAlpha", "MultiLight", "SkyIbl", "HdrBloomOn", "HdrHighExposure"):
            w_v, h_v, rgba_v = read_png_rgba(skinned_shots["vulkan"][scene_name])
            w_d, h_d, rgba_d = read_png_rgba(skinned_shots["d3d12"][scene_name])
            assert (w_v, h_v) == (w_d, h_d), f"{scene_name} Vulkan/D3D12 screenshot size mismatch"
            mad = mean_abs_rgb_diff(rgba_v, rgba_d)
            assert mad <= 6.0, f"{scene_name} Vulkan/D3D12 mean abs RGB diff too high: {mad:.2f}"
            backend_diffs.append(f"{scene_name}={mad:.2f}")
        print(f"[RENDER-02/03] Vulkan/D3D12 pixel parity PASS: {', '.join(backend_diffs)}", flush=True)

        print("PASS check_forward_pbr: dual-backend forward PBR + main shadow oracle, prune closure, PKG-03 purity, "
              "validation layer, dev-mode dual-root AssetRef resolution, RENDER-02 skinned PBR & RENDER-03 multi-light/sky/IBL/HDR/Bloom verified")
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