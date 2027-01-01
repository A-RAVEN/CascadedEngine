using System;
using System.Collections.Generic;
using System.Numerics;
using Cascaded.Animation;
using Scripting.Managed.Assets;
using Scripting.Managed.Editor;
using Scripting.Managed.Scene;
using Xunit;

namespace GameInputTests;

public sealed class SkeletalAnimationTests
{
    private static Skeleton CreateTwoBoneAsymmetricSkeleton()
    {
        // Joint 0: Root at (0, 0, 0)
        // Joint 1: Child at local (0, 2, 0), parent = 0
        // Bind worlds: Root = I, Child = Translate(0, 2, 0)
        // InverseBindMatrices (row-vector convention): Root = I, Child = Translate(0, -2, 0)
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

    [Fact]
    public void StepInterpolation_LeftClosedRightOpenBoundary_AndLastClamp()
    {
        float[] times = { 0.0f, 1.0f, 2.0f };
        Vector3[] values = { new(1, 0, 0), new(2, 0, 0), new(3, 0, 0) };
        int cursor = 0;

        // Before first frame -> clamp to 0
        Assert.Equal(values[0], AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, -0.5f, ref cursor));
        // Exactly at t=0 -> 0
        Assert.Equal(values[0], AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 0.0f, ref cursor));
        // Just before t=1 -> still 0
        Assert.Equal(values[0], AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 0.9999f, ref cursor));
        // CRITICAL BOUNDARY: exactly at t=1.0 -> MUST be values[1] (NOT stale values[0]!)
        Assert.Equal(values[1], AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 1.0f, ref cursor));
        Assert.Equal(values[1], AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 1.5f, ref cursor));
        // Exactly at last keyframe t=2.0 -> values[2]
        Assert.Equal(values[2], AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 2.0f, ref cursor));
        // Past end -> clamp to last
        Assert.Equal(values[2], AnimationSampler.SampleVec3(times, values, AnimationInterpolation.Step, 5.0f, ref cursor));
    }

    [Fact]
    public void LinearQuaternion_ShortestArcAcrossOppositeHemisphere()
    {
        // q0 = identity; q1 = negated +90 deg around Y (same orientation, opposite hemisphere: dot < 0)
        var q0 = Quaternion.Identity;
        var q1Pos = Quaternion.CreateFromAxisAngle(Vector3.UnitY, MathF.PI / 2f);
        var q1Neg = new Quaternion(-q1Pos.X, -q1Pos.Y, -q1Pos.Z, -q1Pos.W);
        Assert.True(Quaternion.Dot(q0, q1Neg) < 0f);

        int cursor = 0;
        var mid = AnimationSampler.SampleQuat(
            new[] { 0f, 1f }, new[] { q0, q1Neg }, AnimationInterpolation.Linear, 0.5f, ref cursor);

        // Shortest arc midpoint must be +45 deg around Y (NOT -135 deg!)
        var expected = Quaternion.CreateFromAxisAngle(Vector3.UnitY, MathF.PI / 4f);
        float dot = MathF.Abs(Quaternion.Dot(mid, expected));
        Assert.InRange(dot, 0.9999f, 1.0001f);
    }

    [Fact]
    public void CubicSplineHermite_ExactAnalyticalGroundTruthWithNonUnitDeltaT()
    {
        // Non-unit dt = 2.5 to catch any bug that omits dt or wrongly multiplies value terms by dt!
        float t0 = 1.0f, t1 = 3.5f;
        float dt = t1 - t0; // 2.5
        float s = 0.4f;
        float t = t0 + s * dt; // 2.0

        Vector3 v0 = new(1f, 2f, 3f);
        Vector3 outTan0 = new(0.5f, -1.0f, 2.0f);
        Vector3 inTan1 = new(-0.25f, 1.5f, -0.5f);
        Vector3 v1 = new(5f, 4f, 9f);

        // Triplets: (in0, v0, out0), (in1, v1, out1)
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

        Assert.InRange(Vector3.Distance(expected, actual), 0f, 1e-5f);
    }

    [Fact]
    public void Crossfade_UncoveredJointBindPoseFallback_AndLoopWrapEvents()
    {
        var skel = CreateTwoBoneAsymmetricSkeleton();

        // Clip A animates ONLY Root translation to (10, 0, 0); Child is uncovered (must stay at bind pose (0, 2, 0)).
        var clipA = new AnimationClip
        {
            Duration = 1.0f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root",
                    JointIndex = 0,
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

        // Clip B animates ONLY Child translation to (0, 4, 0); Root is uncovered (must fall back to bind (0, 0, 0)!).
        var clipB = new AnimationClip
        {
            Duration = 1.0f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Child",
                    JointIndex = 1,
                    TranslationTimes = new[] { 0f, 1f },
                    TranslationValues = new[] { new Vector3(0, 4, 0), new Vector3(0, 4, 0) },
                },
            },
        };

        var anim = new AnimatorInstance("hero", skel);
        anim.Play(clipA, crossfadeSeconds: 0f, loop: true);

        // Advance across loop wrap: t=0.7 -> t=0.3 (next loop) must fire StepR (0.8) then StepL (0.2) in exact order!
        var fired = new List<string>();
        anim.Scrub(0.7f); // Scrub MUST NOT fire events!
        Assert.Empty(anim.LastTriggeredEvents);
        anim.Playing = true;
        anim.Update(0.6f, ev => fired.Add(ev.Name));
        Assert.Equal(new[] { "StepR", "StepL" }, fired);

        // Start 0.4s crossfade from ClipA (Root=(10,0,0), Child=(0,2,0)) to ClipB (Root=bind(0,0,0), Child=(0,4,0)).
        anim.Play(clipB, crossfadeSeconds: 0.4f, loop: true);
        anim.Update(0.2f); // alpha = 0.5
        Assert.True(anim.IsCrossfading);
        Assert.InRange(Vector3.Distance(new Vector3(5, 0, 0), anim.LocalPose[0].Translation), 0f, 1e-4f);
        Assert.InRange(Vector3.Distance(new Vector3(0, 3, 0), anim.LocalPose[1].Translation), 0f, 1e-4f);

        // Finish crossfade -> PreviousClip cleared, Root strictly at bind (0,0,0) (no stale 10!), Child at (0,4,0)
        anim.Update(0.25f);
        Assert.False(anim.IsCrossfading);
        Assert.InRange(Vector3.Distance(Vector3.Zero, anim.LocalPose[0].Translation), 0f, 1e-4f);
        Assert.InRange(Vector3.Distance(new Vector3(0, 4, 0), anim.LocalPose[1].Translation), 0f, 1e-4f);
    }

    [Fact]
    public void AsymmetricTwoBoneFk_BoneSocket_AndGpuTransposeEquivalence()
    {
        // Non-symmetric rotation + non-zero translation on both bones + entity world matrix to prove zero transpose errors!
        var skel = CreateTwoBoneAsymmetricSkeleton();
        var rootRot = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 2f); // +90 deg CCW around Z: (0,2,0) -> (-2,0,0)
        var childRot = Quaternion.CreateFromAxisAngle(Vector3.UnitX, MathF.PI / 2f); // +90 deg around X
        var poses = new[]
        {
            new JointLocalPose(new Vector3(1, 0, 0), rootRot, Vector3.One),
            new JointLocalPose(new Vector3(0, 2, 0), childRot, Vector3.One),
        };

        var boneWorlds = new Matrix4x4[2];
        var skinMats = new Matrix4x4[2];
        SkeletonPoseEvaluator.EvaluateForwardKinematics(skel, poses, boneWorlds, skinMats);

        // Expected Root world: Rz(90) * T(1,0,0)
        // Expected Child local: Rx(90) * T(0,2,0)
        // Expected Child world: ChildLocal * RootWorld -> origin at (0,2,0)*Rz(90)+T(1,0,0) = (-2,0,0)+(1,0,0) = (-1, 0, 0)
        Assert.InRange(Vector3.Distance(new Vector3(-1, 0, 0), boneWorlds[1].Translation), 0f, 1e-4f);

        // Test vertex at bind-space (0, 2, 1) bound 100% to Child:
        // 1. Apply invBindChild = T(0, -2, 0) -> joint-local (0, 0, 1)
        // 2. Apply child local Rx(90) * T(0, 2, 0): (0,0,1) rotated +90 around X = (0,-1,0), + (0,2,0) = (0,1,0)
        // 3. Apply root Rz(90) * T(1, 0, 0): (0,1,0) rotated +90 around Z = (-1,0,0), + (1,0,0) = (0,0,0)!!
        Vector3 vSkinned = SkeletonPoseEvaluator.ComputeCpuReferenceSkinnedPosition(
            new Vector3(0, 2, 1), 1, 0, 0, 0, new Vector4(1, 0, 0, 0), skinMats);
        Assert.InRange(Vector3.Distance(new Vector3(0, 0, 0), vSkinned), 0f, 1e-4f);

        // Verify GPU single-Transpose packing matches HLSL column-vector mul(gpuSkinM, float4(pos, 1))!
        var gpuMats = new Matrix4x4[2];
        SkeletonPoseEvaluator.PackForGpuUpload(skinMats, gpuMats);
        var gm = gpuMats[1];
        Vector4 p = new(0, 2, 1, 1);
        Vector3 hlslMul = new(
            gm.M11 * p.X + gm.M12 * p.Y + gm.M13 * p.Z + gm.M14 * p.W,
            gm.M21 * p.X + gm.M22 * p.Y + gm.M23 * p.Z + gm.M24 * p.W,
            gm.M31 * p.X + gm.M32 * p.Y + gm.M33 * p.Z + gm.M34 * p.W);
        Assert.InRange(Vector3.Distance(vSkinned, hlslMul), 0f, 1e-5f);

        // Verify bone socket with non-identity entity world matrix
        var entityWorld = Matrix4x4.CreateTranslation(10, 20, 30);
        Assert.True(SkeletonPoseEvaluator.TryGetBoneWorldMatrix(skel, boneWorlds, entityWorld, "Child", out var socketWorld));
        Assert.InRange(Vector3.Distance(new Vector3(9, 20, 30), socketWorld.Translation), 0f, 1e-4f);
    }

    [Fact]
    public void AnimationSystem_ParallelVsSerial_BitForBitIdenticalAcross16Characters()
    {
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
        var parallelList = new List<AnimatorInstance>();
        for (int i = 0; i < 16; ++i)
        {
            var a = new AnimatorInstance($"char_{i}", skel);
            var b = new AnimatorInstance($"char_{i}", skel);
            a.Speed = 0.5f + i * 0.13f;
            b.Speed = 0.5f + i * 0.13f;
            a.Play(clip, 0f, loop: true);
            b.Play(clip, 0f, loop: true);
            serialList.Add(a);
            parallelList.Add(b);
        }

        var system = new AnimationSystem();
        for (int step = 0; step < 5; ++step)
        {
            system.UpdateAll(serialList, 0.17f, tasks: null, forceSerial: true);
            system.UpdateAll(parallelList, 0.17f, tasks: null, forceSerial: false);
        }

        for (int i = 0; i < 16; ++i)
        {
            var sMats = serialList[i].SkinMatrices;
            var pMats = parallelList[i].SkinMatrices;
            Assert.Equal(sMats.Length, pMats.Length);
            for (int j = 0; j < sMats.Length; ++j)
                Assert.Equal(sMats[j], pMats[j]);
        }
    }

    [Fact]
    public void SkinnedComponents_SourceGeneratorRoundTrip_DualWriteAssetRefs_AndNonDestructivePreview()
    {
        var registry = new SceneComponentRegistry();
        Cascaded.Generated.Cascaded.Animation.SceneComponents.Register(registry);

        Assert.NotNull(registry.Find(SkinnedMeshRenderer.ComponentId));
        Assert.NotNull(registry.Find(Animator.ComponentId));

        string meshGuid = AssetMeta.NewGuid();
        string skelGuid = AssetMeta.NewGuid();
        string clipGuid = AssetMeta.NewGuid();
        var entity = new Entity { Id = "hero", Name = "Hero" };
        entity.SetComponent(new SkinnedMeshRenderer
        {
            Mesh = new AssetRef<Mesh>("Characters/.imported/Hero/Hero.mesh", meshGuid),
            Skeleton = new AssetRef<Skeleton>("Characters/.imported/Hero/Skeleton.skel", skelGuid),
            TintColor = new Vector3(0.8f, 0.5f, 0.2f),
            CastShadows = true,
        }, registry);
        entity.SetComponent(new Animator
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

        // Verify round-trip preserves dual-write GUIDs & paths cleanly!
        var decoded = SceneCodec.Decode(encodedBefore, "AnimScene.scene");
        var decEnt = decoded.FindEntity("hero")!;
        Assert.True(decEnt.TryGetComponent<SkinnedMeshRenderer>(out var smr, registry));
        Assert.Equal(meshGuid, smr.Mesh.Guid);
        Assert.Equal("Characters/.imported/Hero/Hero.mesh", smr.Mesh.Key);
        Assert.Equal(skelGuid, smr.Skeleton.Guid);
        Assert.True(decEnt.TryGetComponent<Animator>(out var anim, registry));
        Assert.Equal(clipGuid, anim.DefaultClip.Guid);
        Assert.Equal(1.5f, anim.Speed);

        // Verify EditorSceneDocument.AnimationPreviewSession is 100% non-destructive (never mutates scene JSON)!
        var preview = new EditorSceneDocument.AnimationPreviewSession();
        preview.SyncTarget("hero", "Characters/.imported/Hero/Idle.anim", 2.0f);
        preview.TogglePlay();
        Assert.True(preview.Playing);
        preview.Scrub(1.25f);
        Assert.False(preview.Playing);
        Assert.Equal(1.25f, preview.Time);
        Assert.True(encodedBefore.AsSpan().SequenceEqual(SceneCodec.Encode(scene)));
        preview.Reset();
        Assert.Null(preview.EntityId);
        Assert.Equal(0f, preview.Time);
    }
}
