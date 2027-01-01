#!/usr/bin/env python3
"""ANIM-02 Dual-Backend GPU Skinning Pixel Regression & Standalone Export Verification.

Verifies end-to-end without stealing OS focus:
1. SkinnedLit.slang compiles cleanly on BOTH Vulkan (SPIR-V) and D3D12 (DXIL) with 0 warnings/errors.
2. External project created via SDK with --packages Math3D,Animation imports a programmatic
   asymmetric 2-bone skinned .glb (2 clips: Idle + UnusedClip) via real C# CascadedEditor --import-artifacts.
3. Exported via Tools/export_standalone.py --prune-assets:
   - Cascaded.Animation.dll IS present in animated export;
   - UnusedClip.anim IS pruned; 0 .glb files leaked;
   - Non-animated project export (TwoPass2D) has 0 Cascaded.Animation.dll leak (PKG-03 purity).
4. Exported CascadedPlayer.exe runs on BOTH Vulkan and D3D12 (headless GPU readback PNG):
   - Evaluates 2 independent skinned instances via AnimationSystem.UpdateAll (ScriptTaskScope.ParallelFor)
     and renders via SkinnedMeshGpuRenderer (0 extra upload submissions, 0 steady ShaderStruct allocs);
   - Verifies GPU-rendered pixels at the exact screen coordinates predicted by the CPU reference
     skinning oracle (SkeletonPoseEvaluator.ComputeCpuReferenceSkinnedPosition) match expected colors
     AND old undeformed tip position is background clear color (proving exact matrix order & GPU skinning!).
"""
from __future__ import annotations

import argparse
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

sys.dont_write_bytecode = True

REPO_ROOT = Path(__file__).resolve().parents[1]


def run(cmd: list[str], cwd: Path, env: dict[str, str] | None = None, timeout: int = 180) -> subprocess.CompletedProcess[str]:
    res = subprocess.run(cmd, cwd=cwd, env=env, text=True, capture_output=True, timeout=timeout)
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


def sample_region_rgb(rgba: bytes, w: int, h: int, cx: int, cy: int, radius: int = 3) -> tuple[float, float, float]:
    r_sum = g_sum = b_sum = 0.0
    cnt = 0
    for dy in range(-radius, radius + 1):
        py = max(0, min(h - 1, cy + dy))
        for dx in range(-radius, radius + 1):
            px = max(0, min(w - 1, cx + dx))
            off = (py * w + px) * 4
            r_sum += rgba[off]
            g_sum += rgba[off + 1]
            b_sum += rgba[off + 2]
            cnt += 1
    return r_sum / cnt, g_sum / cnt, b_sum / cnt


def build_two_bone_skinned_glb() -> bytes:
    """Build a 2-bone skinned quad (bound 100% to Child bone at local (0, 2, 0)) with Idle & UnusedClip."""
    # Quad centered around (0, 2, 0) in bind space: [-0.6..0.6, 1.4..2.6, 0]
    positions = [
        -0.6, 1.4, 0.0,
         0.6, 1.4, 0.0,
         0.6, 2.6, 0.0,
        -0.6, 2.6, 0.0,
    ]
    normals = [0.0, 0.0, 1.0] * 4
    uvs = [0.0, 0.0, 1.0, 0.0, 1.0, 1.0, 0.0, 1.0]
    # All 4 vertices weighted 100% to joint 1 (Child)
    joints = [1, 0, 0, 0] * 4
    weights = [1.0, 0.0, 0.0, 0.0] * 4
    indices = [0, 1, 2, 0, 2, 3]

    # InverseBindMatrices: joint 0 (Root) = I, joint 1 (Child at Y=2) = Translate(0, -2, 0)
    ibm_root = [
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1,
    ]
    ibm_child = [
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, -2, 0, 1,
    ]

    # Idle clip: rotates Root by +90 deg CCW around Z over [0, 1], moving Child from (0,2,0) -> (-2,0,0)!
    # At t=0: q = (0,0,0,1); at t=1: q = (0, 0, sin(45), cos(45))
    s45 = math.sin(math.pi / 4.0)
    c45 = math.cos(math.pi / 4.0)
    idle_times = [0.0, 1.0]
    idle_rots = [0.0, 0.0, 0.0, 1.0, 0.0, 0.0, s45, c45]

    # UnusedClip: should be pruned by --prune-assets!
    unused_times = [0.0, 1.0]
    unused_trans = [0.0, 2.0, 0.0, 0.0, 5.0, 0.0]

    buf = bytearray()
    def append_bytes(data: bytes) -> tuple[int, int]:
        while len(buf) % 4 != 0:
            buf.append(0)
        off = len(buf)
        buf.extend(data)
        return off, len(data)

    pos_off, pos_len = append_bytes(struct.pack(f"<{len(positions)}f", *positions))
    nrm_off, nrm_len = append_bytes(struct.pack(f"<{len(normals)}f", *normals))
    uv_off, uv_len = append_bytes(struct.pack(f"<{len(uvs)}f", *uvs))
    jnt_off, jnt_len = append_bytes(struct.pack(f"<{len(joints)}H", *joints))
    wgt_off, wgt_len = append_bytes(struct.pack(f"<{len(weights)}f", *weights))
    idx_off, idx_len = append_bytes(struct.pack(f"<{len(indices)}H", *indices))
    ibm_off, ibm_len = append_bytes(struct.pack("<32f", *(ibm_root + ibm_child)))
    it_off, it_len = append_bytes(struct.pack("<2f", *idle_times))
    ir_off, ir_len = append_bytes(struct.pack("<8f", *idle_rots))
    ut_off, ut_len = append_bytes(struct.pack("<2f", *unused_times))
    uv2_off, uv2_len = append_bytes(struct.pack("<6f", *unused_trans))

    gltf = {
        "asset": {"version": "2.0"},
        "buffers": [{"byteLength": len(buf)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": pos_off, "byteLength": pos_len},
            {"buffer": 0, "byteOffset": nrm_off, "byteLength": nrm_len},
            {"buffer": 0, "byteOffset": uv_off, "byteLength": uv_len},
            {"buffer": 0, "byteOffset": jnt_off, "byteLength": jnt_len},
            {"buffer": 0, "byteOffset": wgt_off, "byteLength": wgt_len},
            {"buffer": 0, "byteOffset": idx_off, "byteLength": idx_len},
            {"buffer": 0, "byteOffset": ibm_off, "byteLength": ibm_len},
            {"buffer": 0, "byteOffset": it_off, "byteLength": it_len},
            {"buffer": 0, "byteOffset": ir_off, "byteLength": ir_len},
            {"buffer": 0, "byteOffset": ut_off, "byteLength": ut_len},
            {"buffer": 0, "byteOffset": uv2_off, "byteLength": uv2_len},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3"},
            {"bufferView": 1, "componentType": 5126, "count": 4, "type": "VEC3"},
            {"bufferView": 2, "componentType": 5126, "count": 4, "type": "VEC2"},
            {"bufferView": 3, "componentType": 5123, "count": 4, "type": "VEC4"},
            {"bufferView": 4, "componentType": 5126, "count": 4, "type": "VEC4"},
            {"bufferView": 5, "componentType": 5123, "count": 6, "type": "SCALAR"},
            {"bufferView": 6, "componentType": 5126, "count": 2, "type": "MAT4"},
            {"bufferView": 7, "componentType": 5126, "count": 2, "type": "SCALAR"},
            {"bufferView": 8, "componentType": 5126, "count": 2, "type": "VEC4"},
            {"bufferView": 9, "componentType": 5126, "count": 2, "type": "SCALAR"},
            {"bufferView": 10, "componentType": 5126, "count": 2, "type": "VEC3"},
        ],
        "meshes": [{
            "name": "ArmQuad",
            "primitives": [{
                "attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2, "JOINTS_0": 3, "WEIGHTS_0": 4},
                "indices": 5,
            }],
        }],
        "nodes": [
            {"name": "Root", "children": [1], "translation": [0, 0, 0]},
            {"name": "Child", "translation": [0, 2, 0]},
            {"name": "ArmMesh", "mesh": 0, "skin": 0},
        ],
        "skins": [{"name": "ArmRig", "joints": [0, 1], "inverseBindMatrices": 6}],
        "animations": [
            {
                "name": "Idle",
                "samplers": [{"input": 7, "output": 8, "interpolation": "LINEAR"}],
                "channels": [{"sampler": 0, "target": {"node": 0, "path": "rotation"}}],
            },
            {
                "name": "UnusedClip",
                "samplers": [{"input": 9, "output": 10, "interpolation": "LINEAR"}],
                "channels": [{"sampler": 0, "target": {"node": 1, "path": "translation"}}],
            },
        ],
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


GAME_SCRIPT_CS = r"""
using System;
using System.Collections.Generic;
using System.IO;
using System.Numerics;
using Cascaded.Animation;
using Cascaded.Math3D;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace AnimCheck;

public sealed class AnimCheckProject : IGameScript, IProjectRendering, IProjectSceneComponents
{
    public void RegisterSceneComponents(SceneComponentRegistry registry)
    {
        AnimationSceneComponents.Register(registry);
    }

    public void RegisterPipelines(RenderPipelines registrations)
    {
        registrations.RegisterGraph(ViewportPurpose.Preview, () => new AnimCheckPipeline());
        registrations.RegisterGraph(ViewportPurpose.Game, () => new AnimCheckPipeline());
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}

internal sealed class AnimCheckPipeline : IViewportPipeline
{
    private readonly SkinnedMeshGpuRenderer gpu = new();
    private readonly AnimationSystem animSystem = new();
    private Mesh mesh;
    private Skeleton skeleton;
    private AnimationClip idleClip;
    private AnimationClip rotatedHoldClip;
    private AnimatorInstance instBind;
    private AnimatorInstance instRotated;
    private AnimatorInstance instCrossfade;
    private AnimatorInstance instCrossfadeSerial;
    private readonly List<AnimatorInstance> crowdInstances = new();
    private readonly List<AnimatorInstance> crowdSerialRef = new();
    private int frameIndex;
    private bool loggedOracle;

    private void EnsureLoaded()
    {
        if (mesh != null) return;
        string root = AssetDatabase.Current.Registry.GetResourceRootPath();
        string baseDir = Path.Combine(root, "Characters", ".imported", "Arm");
        mesh = Mesh.ParseMesh(File.ReadAllBytes(Path.Combine(baseDir, "Arm.mesh")), "Arm.mesh");
        skeleton = Skeleton.Parse(File.ReadAllBytes(Path.Combine(baseDir, "Skeleton.skel")), "Skeleton.skel");
        idleClip = AnimationClip.Parse(File.ReadAllBytes(Path.Combine(baseDir, "Idle.anim")), "Idle.anim");

        // Constant +90 deg Z clip for deterministic crossfade midpoint (alpha = 0.5 -> +45 deg Z)
        var rot90 = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 2f);
        rotatedHoldClip = new AnimationClip
        {
            Duration = 1.0f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root",
                    JointIndex = 0,
                    RotationTimes = new[] { 0f, 1f },
                    RotationValues = new[] { rot90, rot90 },
                },
            },
        };

        instBind = new AnimatorInstance("bind_char", skeleton);
        instBind.Play(idleClip, 0f, loop: false);
        instBind.Scrub(0.0f);

        instRotated = new AnimatorInstance("rot_char", skeleton);
        instRotated.Play(idleClip, 0f, loop: false);
        instRotated.Scrub(1.0f);

        // Crossfade midpoint: start at bind (t=0 of idleClip) and crossfade 0.5/1.0 into rotatedHoldClip -> +45 deg Z!
        instCrossfade = new AnimatorInstance("fade_char", skeleton);
        instCrossfade.Play(idleClip, 0f, loop: false);
        instCrossfade.Scrub(0.0f);
        instCrossfade.Play(rotatedHoldClip, crossfadeSeconds: 1.0f, loop: true);
        instCrossfade.Speed = 0f;
        instCrossfade.Update(0.5f); // alpha = 0.5

        instCrossfadeSerial = new AnimatorInstance("fade_char_ref", skeleton);
        instCrossfadeSerial.Play(idleClip, 0f, loop: false);
        instCrossfadeSerial.Scrub(0.0f);
        instCrossfadeSerial.Play(rotatedHoldClip, crossfadeSeconds: 1.0f, loop: true);
        instCrossfadeSerial.Speed = 0f;
        instCrossfadeSerial.Update(0.5f);

        // 140 extra 2-bone characters (>256 total skin matrices -> forces 2x StructuredBuffer growth to 512!)
        for (int i = 0; i < 140; ++i)
        {
            var a = new AnimatorInstance($"crowd_{i}", skeleton) { Speed = 0.5f + (i % 5) * 0.1f };
            var b = new AnimatorInstance($"crowd_{i}", skeleton) { Speed = 0.5f + (i % 5) * 0.1f };
            a.Play(idleClip, 0f, loop: true);
            b.Play(idleClip, 0f, loop: true);
            crowdInstances.Add(a);
            crowdSerialRef.Add(b);
        }
    }

    public bool Render(ViewportFrame frame)
    {
        EnsureLoaded();
        frameIndex++;

        // Evaluate 140 characters via REAL engine ScriptTaskScope.ParallelFor and assert bit-for-bit match vs serial!
        ScriptTaskScope taskScope = SceneRuntime.Active?.Tasks;
        int taskScopeUsed = taskScope != null ? 1 : 0;
        animSystem.UpdateAll(crowdInstances, 0.016f, tasks: taskScope, forceSerial: false);
        animSystem.UpdateAll(crowdSerialRef, 0.016f, tasks: null, forceSerial: true);
        int parallelExact = 1;
        for (int i = 0; i < crowdInstances.Count; ++i)
        {
            var pa = crowdInstances[i].SkinMatrices;
            var pb = crowdSerialRef[i].SkinMatrices;
            if (pa.Length != pb.Length || pa[0] != pb[0] || pa[1] != pb[1]) { parallelExact = 0; break; }
        }

        var view = Matrix4x4.CreateLookAt(new Vector3(0f, 0.5f, 11.5f), new Vector3(0f, 0.5f, 0f), Space3D.Up);
        var vp = CameraProjection3D.CreateViewProjection(view, 60f, frame.Width, frame.Height, 0.1f, 200f);

        // 4 oracle characters in distinct screen regions:
        // 1) Bind pose (RED): quad tip at (-3.8, 2.0, 0)
        // 2) +90 deg Z rotated (GREEN): quad tip moves from (+3.8, 2.0, 0) -> (+1.8, 0.0, 0)
        // 3) Crossfade midpoint ~+45 deg Z (YELLOW): quad tip at (0.0 - 1.414, 0.5 + 1.414, 0) = (-1.414, 1.914, 0)
        // 4) Unbound/missing Animator empty SkinMatrices fallback (CYAN): stays at bind tip (-3.8, -1.0, 0)
        var modelBind = Matrix4x4.CreateTranslation(-3.8f, 0f, 0f);
        var modelRot = Matrix4x4.CreateTranslation(3.8f, 0f, 0f);
        var modelFade = Matrix4x4.CreateTranslation(0.0f, 0.5f, 0f);
        var modelUnbound = Matrix4x4.CreateTranslation(-3.8f, -3.0f, 0f);

        var subs = new List<SkinnedDrawSubmission>(144)
        {
            new SkinnedDrawSubmission("arm", mesh, modelBind, new Vector4(1f, 0.1f, 0.1f, 1f), instBind.SkinMatrices.ToArray()),
            new SkinnedDrawSubmission("arm", mesh, modelRot, new Vector4(0.1f, 1f, 0.1f, 1f), instRotated.SkinMatrices.ToArray()),
            new SkinnedDrawSubmission("arm", mesh, modelFade, new Vector4(1f, 1f, 0.1f, 1f), instCrossfade.SkinMatrices.ToArray()),
            new SkinnedDrawSubmission("arm", mesh, modelUnbound, new Vector4(0.1f, 1f, 1f, 1f), Array.Empty<Matrix4x4>()),
        };

        // Frame 1 allocates initial 256-matrix palette; Frame 2+ adds 140 crowd instances (287 > 256)
        // to exercise live 2x StructuredBuffer growth (256 -> 512) and deferred old-buffer retirement!
        if (frameIndex >= 2)
        {
            for (int i = 0; i < crowdInstances.Count; ++i)
            {
                var mCrowd = Matrix4x4.CreateScale(0.01f) * Matrix4x4.CreateTranslation(50f + i * 0.1f, -50f, -150f);
                subs.Add(new SkinnedDrawSubmission("arm", mesh, mCrowd, new Vector4(0.5f, 0.5f, 0.5f, 1f), crowdInstances[i].SkinMatrices.ToArray()));
            }
        }

        bool ok = gpu.RecordPass(
            frame.Device, frame.Graph, frame.Color, frame.Width, frame.Height,
            vp, new Vector3(0.05f, 0.08f, 0.25f), subs, clearTarget: true);

        if (ok && frameIndex >= 4 && !loggedOracle)
        {
            loggedOracle = true;
            Vector3 cpuBindLocal = SkeletonPoseEvaluator.ComputeCpuReferenceSkinnedPosition(
                new Vector3(0f, 2f, 0f), 1, 0, 0, 0, new Vector4(1, 0, 0, 0), instBind.SkinMatrices);
            Vector3 cpuRotLocal = SkeletonPoseEvaluator.ComputeCpuReferenceSkinnedPosition(
                new Vector3(0f, 2f, 0f), 1, 0, 0, 0, new Vector4(1, 0, 0, 0), instRotated.SkinMatrices);
            Vector3 cpuFadeLocal = SkeletonPoseEvaluator.ComputeCpuReferenceSkinnedPosition(
                new Vector3(0f, 2f, 0f), 1, 0, 0, 0, new Vector4(1, 0, 0, 0), instCrossfade.SkinMatrices);

            Vector3 cpuBindWorld = Vector3.Transform(cpuBindLocal, modelBind);
            Vector3 cpuRotWorld = Vector3.Transform(cpuRotLocal, modelRot);
            Vector3 cpuOldTipWorld = Vector3.Transform(new Vector3(0f, 2f, 0f), modelRot);
            Vector3 cpuFadeWorld = Vector3.Transform(cpuFadeLocal, modelFade);
            Vector3 cpuUnboundWorld = Vector3.Transform(new Vector3(0f, 2f, 0f), modelUnbound);

            static (int X, int Y) Project(Vector3 world, Matrix4x4 viewProj, uint w, uint h)
            {
                Vector4 clip = Vector4.Transform(new Vector4(world, 1f), viewProj);
                float ndcX = clip.X / clip.W;
                float ndcY = clip.Y / clip.W;
                int px = (int)MathF.Round((ndcX * 0.5f + 0.5f) * w);
                int py = (int)MathF.Round((0.5f - ndcY * 0.5f) * h);
                return (px, py);
            }

            var pBind = Project(cpuBindWorld, vp, frame.Width, frame.Height);
            var pRot = Project(cpuRotWorld, vp, frame.Width, frame.Height);
            var pOld = Project(cpuOldTipWorld, vp, frame.Width, frame.Height);
            var pFade = Project(cpuFadeWorld, vp, frame.Width, frame.Height);
            var pUnbound = Project(cpuUnboundWorld, vp, frame.Width, frame.Height);
            Console.WriteLine(
                $"SKIN_ORACLE bind=({pBind.X},{pBind.Y}) rot=({pRot.X},{pRot.Y}) old=({pOld.X},{pOld.Y}) " +
                $"fade=({pFade.X},{pFade.Y}) unbound=({pUnbound.X},{pUnbound.Y}) " +
                $"extraSubmits={gpu.LastExtraUploadSubmissions} structAllocs={gpu.LastShaderStructAllocations} " +
                $"paletteCap={gpu.SkinMatrixBufferCapacity} taskScopeUsed={taskScopeUsed} parallelExact={parallelExact}");
            Console.Out.Flush();
        }
        return ok;
    }

    public void Dispose() => gpu.Dispose();
}
"""


def main() -> int:
    parser = argparse.ArgumentParser(description="ANIM-02 GPU skinning & standalone export verification")
    parser.add_argument("--config", default="RelWithDebInfo", choices=["RelWithDebInfo", "Debug"])
    args = parser.parse_args()

    preset = "x64-relWithDebugInfo" if args.config == "RelWithDebInfo" else "x64-debug"
    build_dir = REPO_ROOT / "out" / "build" / preset
    bin_dir = build_dir / "bin"

    with tempfile.TemporaryDirectory(prefix="cascaded-anim02-") as tmp:
        tmp_root = Path(tmp)

        # 1. Stage SDK with Animation package (also compiles SkinnedLit.slang & Cascaded.Animation.dll)
        sdk_dir = tmp_root / "sdk"
        run([sys.executable, "-B", "Tools/stage_engine_sdk.py", "--config", args.config, "--output", str(sdk_dir)], REPO_ROOT)
        print("[ANIM-02] 1/5 SDK staged with Animation package + SkinnedLit.slang", flush=True)

        # 2. Create external 3D project with Math3D,Animation & write programmatic skinned GLB
        proj_dir = tmp_root / "AnimDemo"
        run([
            sys.executable, "-B", str(sdk_dir / "tools" / "cascaded_project.py"),
            "new", str(proj_dir), "--name", "AnimDemo", "--template", "3d",
            "--packages", "Math3D,Animation", "--engine-sdk", str(sdk_dir),
        ], REPO_ROOT)

        glb_path = proj_dir / "CAResources" / "Characters" / "Arm.glb"
        glb_path.parent.mkdir(parents=True, exist_ok=True)
        glb_path.write_bytes(build_two_bone_skinned_glb())

        # Replace GameEntry with our AnimCheckProject script
        game_dir = proj_dir / "CAResources" / "Game"
        for cs in list(game_dir.glob("*.cs")):
            cs.unlink()
        (game_dir / "AnimCheckProject.cs").write_text(GAME_SCRIPT_CS, encoding="utf-8")

        # 3. Run real C# --import-artifacts to import Arm.glb -> Arm.mesh + Skeleton.skel + Idle.anim + UnusedClip.anim
        run([str(bin_dir / "CascadedEditor.exe"), "--project", str(proj_dir), "--import-artifacts"], REPO_ROOT)
        manifest = json.loads((proj_dir / "AssetArtifacts.json").read_text(encoding="utf-8"))
        entries = manifest["entries"]
        by_sub = {e.get("subAssetKey", ""): e for e in entries if e["sourcePath"] == "Characters/Arm.glb"}
        for k in ("mesh", "skeleton", "anim:Idle", "anim:UnusedClip"):
            assert k in by_sub, f"Missing subAssetKey {k} in manifest: {by_sub.keys()}"

        # Write valid v5 Main.scene referencing Arm.mesh, Skeleton.skel, Idle.anim (NOT UnusedClip.anim!)
        scene_doc = {
            "formatVersion": 5,
            "assetGuid": "11111111-2222-4333-8444-555555555555",
            "scene": {
                "name": "Main",
                "entities": [
                    {
                        "id": "10000000-0000-4000-8000-000000000001",
                        "name": "ArmCharacter",
                        "transform": {"position": [0, 0, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1]},
                        "components": [
                            {
                                "type": "cascaded.animation.skinned_mesh_renderer",
                                "version": 1,
                                "data": {
                                    "Mesh": {"guid": by_sub["mesh"]["assetGuid"], "path": by_sub["mesh"]["productPath"]},
                                    "Skeleton": {"guid": by_sub["skeleton"]["assetGuid"], "path": by_sub["skeleton"]["productPath"]},
                                    "TintColor": [1, 1, 1],
                                    "CastShadows": True,
                                },
                            },
                            {
                                "type": "cascaded.animation.animator",
                                "version": 1,
                                "data": {
                                    "Skeleton": {"guid": by_sub["skeleton"]["assetGuid"], "path": by_sub["skeleton"]["productPath"]},
                                    "DefaultClip": {"guid": by_sub["anim:Idle"]["assetGuid"], "path": by_sub["anim:Idle"]["productPath"]},
                                    "Speed": 1.0,
                                    "Loop": True,
                                    "PlayOnStart": True,
                                },
                            },
                        ],
                    }
                ],
            },
        }
        scene_path = proj_dir / "CAAssets" / "Scenes" / "Main.scene"
        scene_path.parent.mkdir(parents=True, exist_ok=True)
        scene_path.write_text(json.dumps(scene_doc, indent=2), encoding="utf-8")

        # Validate check_assets.py + build project (compiles SkinnedLit.slang on Vulkan & D3D12 + GameScripts.dll!)
        run([sys.executable, "-B", str(sdk_dir / "tools" / "check_assets.py"), "--project", str(proj_dir), "--verify-artifact-hashes"], REPO_ROOT)
        build_res = run([
            sys.executable, "-B", str(sdk_dir / "tools" / "cascaded_project.py"),
            "build", str(proj_dir), "--engine-sdk", str(sdk_dir), "--backend", "all",
        ], REPO_ROOT)
        assert "warning" not in build_res.stderr.lower(), f"Shader warnings detected:\n{build_res.stderr}"
        print("[ANIM-02] 2/5 SkinnedLit.slang compiled cleanly (Vulkan SPIR-V + D3D12 DXIL) & check_assets PASS", flush=True)

        # 4. Export animated project with --prune-assets & verify per-clip pruning + zero .glb leak + Animation DLL present
        export_dir = tmp_root / "export-anim"
        run([
            sys.executable, "-B", str(sdk_dir / "tools" / "export_standalone.py"),
            "--project", str(proj_dir), "--output", str(export_dir),
            "--backend", "all", "--prune-assets", "--engine-sdk", str(sdk_dir),
        ], REPO_ROOT)
        assert (export_dir / "Game" / "Cascaded.Animation.dll").is_file(), "Missing Cascaded.Animation.dll in animated export"
        assert (export_dir / "CAAssets" / by_sub["mesh"]["productPath"]).is_file(), "Missing Arm.mesh"
        assert (export_dir / "CAAssets" / by_sub["skeleton"]["productPath"]).is_file(), "Missing Skeleton.skel"
        assert (export_dir / "CAAssets" / by_sub["anim:Idle"]["productPath"]).is_file(), "Missing Idle.anim"
        assert not (export_dir / "CAAssets" / by_sub["anim:UnusedClip"]["productPath"]).exists(), "UnusedClip.anim was NOT pruned!"
        assert not list(export_dir.rglob("*.glb")), "Raw .glb leaked into export!"

        # PKG-03 purity: create & export a clean non-animated 2D project and confirm zero Cascaded.Animation.dll leak!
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
        assert not list(export_2d.rglob("*Animation*")), "Cascaded.Animation.dll leaked into non-animated 2D export!"
        print("[ANIM-02] 3/5 Standalone export pruning, zero .glb leak & PKG-03 purity PASS", flush=True)

        # 5. Dual-backend (Vulkan & D3D12) GPU skinning pixel regression vs CPU reference oracle!
        clean_env = {k: v for k, v in os.environ.items() if not k.upper().startswith("CASCADED_")}
        for backend in ("vulkan", "d3d12"):
            shot_path = tmp_root / f"skinned_{backend}.png"
            player_res = run([
                str(export_dir / "CascadedPlayer.exe"),
                "--backend", backend,
                "--headless", "6",
                "--screenshot", str(shot_path),
            ], export_dir, env=clean_env, timeout=90)
            oracle_line = None
            for line in (player_res.stdout + "\n" + player_res.stderr).splitlines():
                if "SKIN_ORACLE" in line:
                    oracle_line = line.strip()
                    break
            assert oracle_line is not None, f"[{backend}] Missing SKIN_ORACLE output:\n{player_res.stdout}\n{player_res.stderr}"
            assert "extraSubmits=0" in oracle_line, f"[{backend}] Expected extraSubmits=0: {oracle_line}"
            assert "structAllocs=0" in oracle_line, f"[{backend}] Expected steady structAllocs=0: {oracle_line}"
            assert "taskScopeUsed=1" in oracle_line, f"[{backend}] Expected real ScriptTaskScope used: {oracle_line}"
            assert "parallelExact=1" in oracle_line, f"[{backend}] Expected serial vs ScriptTaskScope bit-exact: {oracle_line}"
            palette_cap = int(oracle_line.split("paletteCap=")[1].split()[0])
            assert palette_cap >= 512, f"[{backend}] Expected 2x palette growth >=512, got {palette_cap}: {oracle_line}"

            def parse_xy(tag: str) -> tuple[int, int]:
                token = oracle_line.split(f"{tag}=(")[1].split(")")[0]
                xs, ys = token.split(",")
                return int(xs), int(ys)

            bx, by = parse_xy("bind")
            rx, ry = parse_xy("rot")
            ox, oy = parse_xy("old")
            fx, fy = parse_xy("fade")
            ux, uy = parse_xy("unbound")

            def verify_oracle_png(png_path: Path, mode_label: str) -> str:
                w, h, rgba = read_png_rgba(png_path)
                r_bind, g_bind, b_bind = sample_region_rgb(rgba, w, h, bx, by)
                r_rot, g_rot, b_rot = sample_region_rgb(rgba, w, h, rx, ry)
                r_old, g_old, b_old = sample_region_rgb(rgba, w, h, ox, oy)
                r_fade, g_fade, b_fade = sample_region_rgb(rgba, w, h, fx, fy)
                r_unb, g_unb, b_unb = sample_region_rgb(rgba, w, h, ux, uy)

                assert r_bind > g_bind + 60 and r_bind > b_bind + 40, (
                    f"[{backend}:{mode_label}] bind({bx},{by}) expected RED, got RGB=({r_bind:.1f},{g_bind:.1f},{b_bind:.1f})"
                )
                assert g_rot > r_rot + 60 and g_rot > b_rot + 40, (
                    f"[{backend}:{mode_label}] rot({rx},{ry}) expected GREEN, got RGB=({r_rot:.1f},{g_rot:.1f},{b_rot:.1f})"
                )
                assert b_old > g_old + 15 and g_old < 45, (
                    f"[{backend}:{mode_label}] old({ox},{oy}) expected sky, got RGB=({r_old:.1f},{g_old:.1f},{b_old:.1f})"
                )
                assert r_fade > b_fade + 50 and g_fade > b_fade + 50, (
                    f"[{backend}:{mode_label}] crossfade({fx},{fy}) expected YELLOW, got RGB=({r_fade:.1f},{g_fade:.1f},{b_fade:.1f})"
                )
                assert g_unb > r_unb + 50 and b_unb > r_unb + 50, (
                    f"[{backend}:{mode_label}] unbound({ux},{uy}) expected CYAN bind-pose fallback, got RGB=({r_unb:.1f},{g_unb:.1f},{b_unb:.1f})"
                )
                return (
                    f"bind=RGB({r_bind:.0f},{g_bind:.0f},{b_bind:.0f}) "
                    f"rot=RGB({r_rot:.0f},{g_rot:.0f},{b_rot:.0f}) "
                    f"fade=RGB({r_fade:.0f},{g_fade:.0f},{b_fade:.0f}) "
                    f"unbound=RGB({r_unb:.0f},{g_unb:.0f},{b_unb:.0f}) "
                    f"old=RGB({r_old:.0f},{g_old:.0f},{b_old:.0f})"
                )

            headless_summary = verify_oracle_png(shot_path, "headless")
            print(f"[ANIM-02] 4/5 [{backend}] GPU skinning oracle PASS (headless, cap={palette_cap}): {headless_summary}", flush=True)

            # 5. Live --background-input + player.screenshot verification (zero focus theft!)
            import ctypes, time
            sys.path.insert(0, str(REPO_ROOT / "Tools"))
            import cascaded as cascaded_cli
            user32 = ctypes.windll.user32
            bg_inst_dir = tmp_root / f"bg-inst-{backend}"
            bg_inst_dir.mkdir(parents=True, exist_ok=True)
            bg_env = dict(clean_env)
            bg_env["CASCADED_INSTANCE_DIR"] = str(bg_inst_dir)
            bg_shot = tmp_root / f"skinned_bg_{backend}.png"
            bg_out = (tmp_root / f"bg_{backend}.out.log").open("w", encoding="utf-8", errors="replace")
            bg_err = (tmp_root / f"bg_{backend}.err.log").open("w", encoding="utf-8", errors="replace")
            bg_proc = subprocess.Popen(
                [str(export_dir / "CascadedPlayer.exe"), "--backend", backend, "--background-input"],
                cwd=str(export_dir), env=bg_env, stdout=bg_out, stderr=bg_err,
            )
            try:
                pipe_name = ""
                deadline = time.monotonic() + 25.0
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
                time.sleep(0.6)
                fg = user32.GetForegroundWindow()
                fg_pid = ctypes.c_ulong(0)
                if fg:
                    user32.GetWindowThreadProcessId(ctypes.c_void_p(fg), ctypes.byref(fg_pid))
                assert int(fg_pid.value) != bg_proc.pid, f"[{backend}:bg] stole OS foreground focus!"
                resp = cascaded_cli.rpc_call(pipe_name, "player.screenshot", {"path": str(bg_shot).replace("\\", "/")}, 15000)
                assert "error" not in resp, f"[{backend}:bg] player.screenshot failed: {resp}"
                bg_summary = verify_oracle_png(bg_shot, "background-input")
                print(f"[ANIM-02] 5/5 [{backend}] --background-input pixel oracle PASS (0 focus theft): {bg_summary}", flush=True)
            finally:
                bg_proc.terminate()
                try:
                    bg_proc.wait(timeout=5)
                except Exception:
                    bg_proc.kill()
                bg_out.close()
                bg_err.close()

    print("PASS check_skeletal_animation: dual-backend GPU skinning oracle + export pruning + PKG-03 purity verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
