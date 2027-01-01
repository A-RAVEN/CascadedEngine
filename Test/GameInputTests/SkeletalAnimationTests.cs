using System;
using System.Collections.Generic;
using System.Numerics;
using System.Threading;
using Cascaded.Animation;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;

internal static class SkeletalAnimationTests
{
    private static void Check(bool cond, string message)
    {
        if (!cond) throw new InvalidOperationException("SkeletalAnimationTests: " + message);
    }

    internal static void Run()
    {
        StepInterpolation_LeftClosedRightOpenBoundary_AndLastClamp();
        LinearQuaternion_ShortestArcAcrossOppositeHemisphere();
        CubicSplineHermite_ExactAnalyticalGroundTruthWithNonUnitDeltaT();
        Crossfade_UncoveredJointBindPoseFallback_AndLoopWrapEvents();
        AdversarialLoopWrapExactDurationBoundary_ZeroAlloc_AndScrubNaN();
        AsymmetricTwoBoneFk_BoneSocket_AndGpuTransposeEquivalence();
        ScriptTaskScopeParallelFor_And_AnimationSystem_BitForBitIdentical();
        SkinnedComponents_SourceGeneratorRoundTrip_DualWriteAssetRefs_AndNonDestructivePreview();
        Console.WriteLine("PASS: ANIM-02 SkeletalAnimationTests (8 suites incl. ScriptTaskScope.ParallelFor, loop boundary & preview)");
    }

    private static Skeleton CreateTwoBoneAsymmetricSkeleton()
    {
        return new Skeleton
        {
            ParentIndices = new[] { -1, 0 },
            JointNames = new[] { "Root", "Child" },
            BindLocalTranslations = new[] { Vector3.Zero, new Vector3(0, 2, 0) },
            BindLocalRotations = new[] { Quaternion.Identity, Quaternion.Identity },
            BindLocalScales = new[] { Vector3.One, Vector3.One },
            InverseBindMatrices = new[]
            {
                Matrix4x4.Identity,
                Matrix4x4.CreateTranslation(0, -2, 0),
            },
        };
    }

    private static void StepInterpolation_LeftClosedRightOpenBoundary_AndLastClamp()
    {
        float[] times = { 0.0f, 1.0f, 2.0f };
        Vector3[] values = { new(1, 0, 0), new(2, 0, 0), new(3, 0, 0) };
        int cursor = 0;

        Check(AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, -0.5f, ref cursor) == values[0], "step before start");
        Check(AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 0.0f, ref cursor) == values[0], "step at 0");
        Check(AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 0.9999f, ref cursor) == values[0], "step before 1");
        Check(AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 1.0f, ref cursor) == values[1], "step exact t=1 boundary");
        Check(AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 1.5f, ref cursor) == values[1], "step mid 1..2");
        Check(AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 2.0f, ref cursor) == values[2], "step exact end");
        Check(AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 5.0f, ref cursor) == values[2], "step past end");
    }

    private static void LinearQuaternion_ShortestArcAcrossOppositeHemisphere()
    {
        var q0 = Quaternion.Identity;
        var q1Pos = Quaternion.CreateFromAxisAngle(Vector3.UnitY, MathF.PI / 2f);
        var q1Neg = new Quaternion(-q1Pos.X, -q1Pos.Y, -q1Pos.Z, -q1Pos.W);
        Check(Quaternion.Dot(q0, q1Neg) < 0f, "expected negative dot");

        int cursor = 0;
        var mid = AnimationSampler.SampleQuat(
            new[] { 0f, 1f }, new[] { q0, q1Neg }, AnimationInterpolation.Linear, 0.5f, ref cursor);

        var expected = Quaternion.CreateFromAxisAngle(Vector3.UnitY, MathF.PI / 4f);
        float dot = MathF.Abs(Quaternion.Dot(mid, expected));
        Check(dot >= 0.9999f && dot <= 1.0001f, $"shortest arc slerp failed: dot={dot}");
    }

    private static void CubicSplineHermite_ExactAnalyticalGroundTruthWithNonUnitDeltaT()
    {
        float t0 = 1.0f, t1 = 3.5f;
        float dt = t1 - t0; // 2.5
        float s = 0.4f;
        float t = t0 + s * dt;

        Vector3 v0 = new(1f, 2f, 3f);
        Vector3 outTan0 = new(0.5f, -1.0f, 2.0f);
        Vector3 inTan1 = new(-0.25f, 1.5f, -0.5f);
        Vector3 v1 = new(5f, 4f, 9f);

        Vector3[] triplets = { Vector3.Zero, v0, outTan0, inTan1, v1, Vector3.Zero };
        int cursor = 0;
        Vector3 actual = AnimationSampler.SampleVec3(
            new[] { t0, t1 }, triplets, AnimationInterpolation.CubicSpline, t, ref cursor);

        float s2 = s * s, s3 = s2 * s;
        float h00 = 2f * s3 - 3f * s2 + 1f;
        float h10 = s3 - 2f * s2 + s;
        float h01 = -2f * s3 + 3f * s2;
        float h11 = s3 - s2;
        Vector3 expected = h00 * v0 + (dt * h10) * outTan0 + h01 * v1 + (dt * h11) * inTan1;

        Check(Vector3.Distance(expected, actual) < 1e-5f, $"CubicSpline mismatch: {actual} vs {expected}");
    }

    private static void Crossfade_UncoveredJointBindPoseFallback_AndLoopWrapEvents()
    {
        var skel = CreateTwoBoneAsymmetricSkeleton();

        var clipA = new AnimationClip
        {
            Duration = 1.0f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root", JointIndex = 0,
                    TranslationTimes = new[] { 0f, 1f },
                    TranslationValues = new[] { new Vector3(10, 0, 0), new Vector3(10, 0, 0) },
                },
            },
            Events = new[]
            {
                new AnimationEvent(0.2f, "StepL"),
                new AnimationEvent(0.8f, "StepR"),
            },
        };

        var clipB = new AnimationClip
        {
            Duration = 1.0f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Child", JointIndex = 1,
                    TranslationTimes = new[] { 0f, 1f },
                    TranslationValues = new[] { new Vector3(0, 4, 0), new Vector3(0, 4, 0) },
                },
            },
        };

        var anim = new AnimatorInstance("hero", skel);
        anim.Play(clipA, crossfadeSeconds: 0f, loop: true);

        var fired = new List<string>();
        anim.Scrub(0.7f);
        Check(anim.LastTriggeredEvents.Count == 0, "Scrub must not fire events");
        anim.Playing = true;
        anim.Update(0.6f, ev => fired.Add(ev.Name));
        Check(fired.Count == 2 && fired[0] == "StepR" && fired[1] == "StepL", $"loop events mismatch: {string.Join(",", fired)}");

        anim.Play(clipB, crossfadeSeconds: 0.4f, loop: true);
        anim.Update(0.2f);
        Check(anim.IsCrossfading, "expected active crossfade");
        Check(Vector3.Distance(new Vector3(5, 0, 0), anim.LocalPose[0].Translation) < 1e-4f, "crossfade Root blend mismatch");
        Check(Vector3.Distance(new Vector3(0, 3, 0), anim.LocalPose[1].Translation) < 1e-4f, "crossfade Child blend mismatch");

        anim.Update(0.25f);
        Check(!anim.IsCrossfading, "crossfade should finish");
        Check(Vector3.Distance(Vector3.Zero, anim.LocalPose[0].Translation) < 1e-4f, "post-crossfade uncovered Root bind fallback failed");
        Check(Vector3.Distance(new Vector3(0, 4, 0), anim.LocalPose[1].Translation) < 1e-4f, "post-crossfade Child mismatch");
    }

    private static void AdversarialLoopWrapExactDurationBoundary_ZeroAlloc_AndScrubNaN()
    {
        var skel = CreateTwoBoneAsymmetricSkeleton();
        var clip = new AnimationClip
        {
            Duration = 1.0f,
            Tracks = Array.Empty<AnimationJointTrack>(),
            Events = new[]
            {
                new AnimationEvent(0.0f, "Start"),
                new AnimationEvent(0.5f, "Mid"),
                new AnimationEvent(1.0f, "EndBoundary"),
            },
        };

        var anim = new AnimatorInstance("boundary", skel);
        anim.Play(clip, 0f, loop: true);

        // 1-wrap: [0.0, 1.2) -> Start, Mid, EndBoundary, Start
        var ev1 = new List<string>();
        anim.Update(1.2f, e => ev1.Add(e.Name));
        int endCount1 = 0;
        foreach (string n in ev1) if (n == "EndBoundary") endCount1++;
        Check(endCount1 == 1, $"1-wrap expected EndBoundary=1, got {endCount1} ({string.Join(",", ev1)})");

        // 2-wraps: [0.2, 2.3) -> Mid, EndBoundary, Start, Mid, EndBoundary, Start
        var ev2 = new List<string>();
        anim.Update(2.1f, e => ev2.Add(e.Name));
        int endCount2 = 0;
        foreach (string n in ev2) if (n == "EndBoundary") endCount2++;
        Check(endCount2 == 2, $"2-wraps expected EndBoundary=2, got {endCount2} ({string.Join(",", ev2)})");

        // Steady & loop-wrap zero-allocation check (warm up pending list capacity first)
        anim.Scrub(0.5f);
        anim.Playing = true;
        anim.Update(1.2f); // warm up
        long allocBefore = GC.GetAllocatedBytesForCurrentThread();
        anim.Update(0.1f); // non-wrap
        anim.Update(1.1f); // 1-wrap
        long allocDelta = GC.GetAllocatedBytesForCurrentThread() - allocBefore;
        Check(allocDelta == 0, $"steady/loop-wrap Update allocated {allocDelta} B (expected 0)");

        // Scrub NaN / +Inf / negative safety
        anim.Scrub(float.NaN);
        Check(float.IsFinite(anim.CurrentTime) && anim.CurrentTime == 0f, $"Scrub(NaN) left CurrentTime={anim.CurrentTime}");
        anim.Scrub(-5f);
        Check(anim.CurrentTime == 0f, $"Scrub(-5) left CurrentTime={anim.CurrentTime}");
        anim.Scrub(float.PositiveInfinity);
        Check(anim.CurrentTime == 1.0f, $"Scrub(+Inf) left CurrentTime={anim.CurrentTime}");
    }

    private static void AsymmetricTwoBoneFk_BoneSocket_AndGpuTransposeEquivalence()
    {
        var skel = CreateTwoBoneAsymmetricSkeleton();
        var rootRot = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 2f);
        var childRot = Quaternion.CreateFromAxisAngle(Vector3.UnitX, MathF.PI / 2f);
        var poses = new[]
        {
            new JointLocalPose(new Vector3(1, 0, 0), rootRot, Vector3.One),
            new JointLocalPose(new Vector3(0, 2, 0), childRot, Vector3.One),
        };

        var boneWorlds = new Matrix4x4[2];
        var skinMats = new Matrix4x4[2];
        SkeletonPoseEvaluator.EvaluateForwardKinematics(skel, poses, boneWorlds, skinMats);

        Check(Vector3.Distance(new Vector3(-1, 0, 0), boneWorlds[1].Translation) < 1e-4f, "Child bone world translation mismatch");

        Vector3 vSkinned = SkeletonPoseEvaluator.ComputeCpuReferenceSkinnedPosition(
            new Vector3(0, 2, 1), 1, 0, 0, 0, new Vector4(1, 0, 0, 0), skinMats);
        Check(Vector3.Distance(Vector3.Zero, vSkinned) < 1e-4f, $"CPU skinned position mismatch: {vSkinned}");

        var gpuMats = new Matrix4x4[2];
        SkeletonPoseEvaluator.PackForGpuUpload(skinMats, gpuMats);
        var gm = gpuMats[1];
        Vector4 p = new(0, 2, 1, 1);
        Vector3 hlslMul = new(
            gm.M11 * p.X + gm.M12 * p.Y + gm.M13 * p.Z + gm.M14 * p.W,
            gm.M21 * p.X + gm.M22 * p.Y + gm.M23 * p.Z + gm.M24 * p.W,
            gm.M31 * p.X + gm.M32 * p.Y + gm.M33 * p.Z + gm.M34 * p.W);
        Check(Vector3.Distance(vSkinned, hlslMul) < 1e-5f, "GPU transpose HLSL mul equivalence failed");

        var entityWorld = Matrix4x4.CreateTranslation(10, 20, 30);
        Check(SkeletonPoseEvaluator.TryGetBoneWorldMatrix(skel, boneWorlds, entityWorld, "Child", out var socketWorld), "TryGetBoneWorldMatrix failed");
        Check(Vector3.Distance(new Vector3(9, 20, 30), socketWorld.Translation) < 1e-4f, "bone socket translation mismatch");
    }

    private static void ScriptTaskScopeParallelFor_And_AnimationSystem_BitForBitIdentical()
    {
        var scope = new ScriptTaskScope(new object());
        try
        {
            // Direct ScriptTaskScope.ParallelFor edge counts + exception + cancellation
            foreach (int n in new[] { 0, 1, 2, 7, 129 })
            {
                int[] output = new int[n];
                scope.ParallelFor(n, (start, end, ct) =>
                {
                    for (int i = start; i < end; ++i) output[i] = i * 3 + 1;
                });
                for (int i = 0; i < n; ++i)
                    Check(output[i] == i * 3 + 1, $"ParallelFor count={n} index {i} mismatch");
            }

            bool threw = false;
            try
            {
                scope.ParallelFor(4, (s, e, ct) => throw new InvalidOperationException("boom"));
            }
            catch (InvalidOperationException ex) when (ex.Message == "boom") { threw = true; }
            Check(threw, "ParallelFor must propagate body exception");

            using var cts = new CancellationTokenSource();
            cts.Cancel();
            bool canceled = false;
            try { scope.ParallelFor(4, (s, e, ct) => { }, cts.Token); }
            catch (OperationCanceledException) { canceled = true; }
            Check(canceled, "ParallelFor must honor canceled token");

            // AnimationSystem.UpdateAll with real ScriptTaskScope vs serial bit-for-bit
            var skel = CreateTwoBoneAsymmetricSkeleton();
            var clip = new AnimationClip
            {
                Duration = 2.0f,
                Tracks = new[]
                {
                    new AnimationJointTrack
                    {
                        JointName = "Root", JointIndex = 0,
                        RotationTimes = new[] { 0f, 1f, 2f },
                        RotationValues = new[]
                        {
                            Quaternion.Identity,
                            Quaternion.CreateFromAxisAngle(Vector3.UnitY, 1.2f),
                            Quaternion.CreateFromAxisAngle(Vector3.UnitX, 0.7f),
                        },
                    },
                    new AnimationJointTrack
                    {
                        JointName = "Child", JointIndex = 1,
                        TranslationTimes = new[] { 0f, 2f },
                        TranslationValues = new[] { new Vector3(0, 2, 0), new Vector3(1, 3, -0.5f) },
                    },
                },
            };

            var serialList = new List<AnimatorInstance>();
            var scopeList = new List<AnimatorInstance>();
            var parallelFallbackList = new List<AnimatorInstance>();
            for (int i = 0; i < 16; ++i)
            {
                var a = new AnimatorInstance($"char_{i}", skel) { Speed = 0.5f + i * 0.13f };
                var b = new AnimatorInstance($"char_{i}", skel) { Speed = 0.5f + i * 0.13f };
                var c = new AnimatorInstance($"char_{i}", skel) { Speed = 0.5f + i * 0.13f };
                a.Play(clip, 0f, loop: true);
                b.Play(clip, 0f, loop: true);
                c.Play(clip, 0f, loop: true);
                serialList.Add(a);
                scopeList.Add(b);
                parallelFallbackList.Add(c);
            }

            var system = new AnimationSystem();
            for (int step = 0; step < 5; ++step)
            {
                system.UpdateAll(serialList, 0.17f, tasks: null, forceSerial: true);
                system.UpdateAll(scopeList, 0.17f, tasks: scope, forceSerial: false);
                system.UpdateAll(parallelFallbackList, 0.17f, tasks: null, forceSerial: false);
            }

            for (int i = 0; i < 16; ++i)
            {
                var sMats = serialList[i].SkinMatrices;
                var scMats = scopeList[i].SkinMatrices;
                var pMats = parallelFallbackList[i].SkinMatrices;
                Check(sMats.Length == scMats.Length && sMats.Length == pMats.Length, "matrix count mismatch");
                for (int j = 0; j < sMats.Length; ++j)
                {
                    Check(sMats[j] == scMats[j], $"ScriptTaskScope parallel mismatch char {i} bone {j}");
                    Check(sMats[j] == pMats[j], $"Parallel.For mismatch char {i} bone {j}");
                }
            }
        }
        finally
        {
            scope.Close();
        }
    }

    private static void SkinnedComponents_SourceGeneratorRoundTrip_DualWriteAssetRefs_AndNonDestructivePreview()
    {
        var registry = new SceneComponentRegistry();
        AnimationSceneComponents.Register(registry);

        Check(registry.Find(SkinnedMeshRenderer.ComponentId) != null, "SkinnedMeshRenderer not registered");
        Check(registry.Find(Animator.ComponentId) != null, "Animator not registered");

        string meshGuid = AssetMeta.NewGuid();
        string skelGuid = AssetMeta.NewGuid();
        string clipGuid = AssetMeta.NewGuid();
        var entity = new Entity { Id = "hero", Name = "Hero" };
        entity.AddComponent(new SkinnedMeshRenderer
        {
            Mesh = new AssetRef<Mesh>("Characters/.imported/Hero/Hero.mesh", meshGuid),
            Skeleton = new AssetRef<Skeleton>("Characters/.imported/Hero/Skeleton.skel", skelGuid),
            TintColor = new Vector3(0.8f, 0.5f, 0.2f),
            CastShadows = true,
        }, registry);
        entity.AddComponent(new Animator
        {
            Skeleton = new AssetRef<Skeleton>("Characters/.imported/Hero/Skeleton.skel", skelGuid),
            DefaultClip = new AssetRef<AnimationClip>("Characters/.imported/Hero/Idle.anim", clipGuid),
            Speed = 1.5f,
            Loop = true,
            PlayOnStart = true,
        }, registry);

        var scene = new Scene { Name = "AnimScene", AssetGuid = AssetMeta.NewGuid() };
        scene.Entities.Add(entity);
        byte[] encodedBefore = SceneCodec.Encode(scene);

        var decoded = SceneCodec.Decode(encodedBefore, "AnimScene.scene");
        var decEnt = decoded.FindEntity("hero")!;
        Check(decEnt.TryGetComponent<SkinnedMeshRenderer>(out var smr, registry), "SkinnedMeshRenderer decode failed");
        Check(smr.Mesh.Guid == meshGuid && smr.Mesh.Key == "Characters/.imported/Hero/Hero.mesh" && smr.Skeleton.Guid == skelGuid,
            "SkinnedMeshRenderer AssetRef round-trip mismatch");
        Check(decEnt.TryGetComponent<Animator>(out var anim, registry), "Animator decode failed");
        Check(anim.DefaultClip.Guid == clipGuid && MathF.Abs(anim.Speed - 1.5f) < 1e-5f, "Animator round-trip mismatch");

        // End-to-end non-destructive Inspector preview -> ViewportFrame.AnimationPreview -> AnimationSystem.ApplyPreviewOverride
        var doc = new EditorSceneDocument();
        doc.animPreview.SyncTarget("hero", "Characters/.imported/Hero/Idle.anim", 2.0f);
        doc.animPreview.TogglePlay();
        Check(doc.animPreview.Playing, "preview TogglePlay failed");
        doc.animPreview.Scrub(1.0f);
        Check(!doc.animPreview.Playing && MathF.Abs(doc.animPreview.Time - 1.0f) < 1e-5f, "preview Scrub failed");

        AnimationPreviewOverride ov = doc.GetAnimationPreviewOverride();
        Check(ov.Active && ov.EntityId == "hero" && MathF.Abs(ov.Time - 1.0f) < 1e-5f, "GetAnimationPreviewOverride mismatch");

        // Construct a Preview ViewportFrame and verify ApplyPreviewOverride updates AnimatorInstance pose without mutating scene!
        var skel = CreateTwoBoneAsymmetricSkeleton();
        var clip = new AnimationClip
        {
            Duration = 2.0f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root", JointIndex = 0,
                    TranslationTimes = new[] { 0f, 2f },
                    TranslationValues = new[] { Vector3.Zero, new Vector3(4, 0, 0) },
                },
            },
        };
        var inst = new AnimatorInstance("hero", skel);
        using var vp = new RenderViewport(ViewportPurpose.Preview);
        var previewFrame = new ViewportFrame(vp, null, 640, 360, () => scene, 1, default, "hero", default, 1.0f, ov);
        bool applied = AnimationSystem.ApplyPreviewOverride(previewFrame, "hero", inst, _ => clip);
        Check(applied, "ApplyPreviewOverride returned false on Preview frame");
        Check(Vector3.Distance(new Vector3(2, 0, 0), inst.LocalPose[0].Translation) < 1e-4f,
            $"ApplyPreviewOverride pose mismatch: {inst.LocalPose[0].Translation}");
        Check(!doc.Dirty && encodedBefore.AsSpan().SequenceEqual(SceneCodec.Encode(scene)),
            "preview mutated scene or set Dirty");

        // Verify Game viewport ignores AnimationPreviewOverride (Preview-only contract)
        using var gameVp = new RenderViewport(ViewportPurpose.Game);
        var gameFrame = new ViewportFrame(gameVp, null, 640, 360, () => scene, 1, default, "hero", default, 1.0f, ov);
        Check(!gameFrame.AnimationPreview.Active, "Game viewport must not expose AnimationPreviewOverride");
        doc.animPreview.Reset();
        Check(!doc.GetAnimationPreviewOverride().Active, "Reset must clear preview override");
    }
}
