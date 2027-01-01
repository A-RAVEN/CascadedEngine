using System;
using System.Collections.Generic;
using System.Numerics;
using System.Text.Json;
using Cascaded.Animation;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Commands;
using Scripting.Managed.Editor;

internal enum AnimTestLocomotion
{
    Idle,
    Move,
    Jump,
    Fall,
    Unused,
}

internal static class AnimPipelineTests
{
    private static void Check(bool cond, string message)
    {
        if (!cond) throw new InvalidOperationException("AnimPipelineTests: " + message);
    }

    internal static void Run()
    {
        StateMachine_Priority_CallerExpression_Topology_And_TriggerExpiry();
        BlendSpace1D_SyncMarkers_PhaseAlignment_And_DominantOnlyEventFilter();
        AvatarMask_Compile_BlendPerBone_And_ApplyAdditive_RowVectorSemantics();
        MontageAsset_GeneratedCodec_And_MontageSlot_Sections_BlendOut();
        NotifyState_Tick_BeginEnd_And_Interrupt_MustEnd();
        Inertializer_QuinticDecay_HighFrequencyInterrupts_UnitQuaternions_ZeroAlloc();
        TwoBoneIK_Reachable_Unreachable_And_LookAt_Clamp();
        PipelineRuntime_MontageInterrupt_Inertializer_ZeroAllocAndSnapshotOnDemand();
        AnimInspectCommand_Json_Mermaid_And_EditorProtocolWhitelist();
        ReviewRegressions_BlendSpace_Inertializer_Montage_Mermaid_Registry_And_Pkg02Prune();
        Console.WriteLine("PASS: ANIM-03 AnimPipelineTests (10 suites incl. FSM/BlendSpace/AvatarMask/Montage/Notify/Inertializer/IK/anim.inspect/PKG-02 prune)");
    }

    // ------------------------------------------------------------------
    // Shared helpers
    // ------------------------------------------------------------------

    private static Skeleton CreateTwoBoneSkeleton()
    {
        return new Skeleton
        {
            ParentIndices = new[] { -1, 0 },
            JointNames = new[] { "Root", "Child" },
            BindLocalTranslations = new[] { Vector3.Zero, new Vector3(0, 1, 0) },
            BindLocalRotations = new[] { Quaternion.Identity, Quaternion.Identity },
            BindLocalScales = new[] { Vector3.One, Vector3.One },
            InverseBindMatrices = new[]
            {
                Matrix4x4.Identity,
                Matrix4x4.CreateTranslation(0, -1, 0),
            },
        };
    }

    private static Skeleton CreateThreeBoneChainSkeleton()
    {
        return new Skeleton
        {
            ParentIndices = new[] { -1, 0, 1 },
            JointNames = new[] { "Root", "Mid", "Eff" },
            BindLocalTranslations = new[] { Vector3.Zero, new Vector3(0, 1, 0), new Vector3(0, 1, 0) },
            BindLocalRotations = new[] { Quaternion.Identity, Quaternion.Identity, Quaternion.Identity },
            BindLocalScales = new[] { Vector3.One, Vector3.One, Vector3.One },
            InverseBindMatrices = new[]
            {
                Matrix4x4.Identity,
                Matrix4x4.CreateTranslation(0, -1, 0),
                Matrix4x4.CreateTranslation(0, -2, 0),
            },
        };
    }

    private static AnimationClip MakeRootRotationClip(float duration, Quaternion rootRotation, params AnimationEvent[] events)
    {
        return new AnimationClip
        {
            Duration = duration,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root",
                    JointIndex = 0,
                    RotationTimes = new[] { 0f, duration },
                    RotationValues = new[] { rootRotation, rootRotation },
                },
            },
            Events = events ?? Array.Empty<AnimationEvent>(),
        };
    }

    private static float SignedAngleZ(Quaternion q)
    {
        if (q.W < 0f) q = new Quaternion(-q.X, -q.Y, -q.Z, -q.W);
        return 2f * MathF.Atan2(q.Z, q.W);
    }

    private static bool IsFiniteQuaternion(Quaternion q) =>
        float.IsFinite(q.X) && float.IsFinite(q.Y) && float.IsFinite(q.Z) && float.IsFinite(q.W);

    private static bool MatrixClose(in Matrix4x4 a, in Matrix4x4 b, float eps)
    {
        return MathF.Abs(a.M11 - b.M11) <= eps && MathF.Abs(a.M12 - b.M12) <= eps &&
               MathF.Abs(a.M13 - b.M13) <= eps && MathF.Abs(a.M14 - b.M14) <= eps &&
               MathF.Abs(a.M21 - b.M21) <= eps && MathF.Abs(a.M22 - b.M22) <= eps &&
               MathF.Abs(a.M23 - b.M23) <= eps && MathF.Abs(a.M24 - b.M24) <= eps &&
               MathF.Abs(a.M31 - b.M31) <= eps && MathF.Abs(a.M32 - b.M32) <= eps &&
               MathF.Abs(a.M33 - b.M33) <= eps && MathF.Abs(a.M34 - b.M34) <= eps &&
               MathF.Abs(a.M41 - b.M41) <= eps && MathF.Abs(a.M42 - b.M42) <= eps &&
               MathF.Abs(a.M43 - b.M43) <= eps && MathF.Abs(a.M44 - b.M44) <= eps;
    }

    private static bool AllMatricesFinite(Matrix4x4[] worlds)
    {
        for (int i = 0; i < worlds.Length; ++i)
        {
            var m = worlds[i];
            if (!float.IsFinite(m.M11) || !float.IsFinite(m.M12) || !float.IsFinite(m.M13) || !float.IsFinite(m.M14) ||
                !float.IsFinite(m.M21) || !float.IsFinite(m.M22) || !float.IsFinite(m.M23) || !float.IsFinite(m.M24) ||
                !float.IsFinite(m.M31) || !float.IsFinite(m.M32) || !float.IsFinite(m.M33) || !float.IsFinite(m.M34) ||
                !float.IsFinite(m.M41) || !float.IsFinite(m.M42) || !float.IsFinite(m.M43) || !float.IsFinite(m.M44))
                return false;
        }
        return true;
    }

    // ------------------------------------------------------------------
    // 1. Declarative FSM: priority, auto-captured expressions, topology, trigger expiry
    // ------------------------------------------------------------------

    private static void StateMachine_Priority_CallerExpression_Topology_And_TriggerExpiry()
    {
        var jumpTrigger = new AnimTrigger();
        float speed = 0f;

        var builder = new AnimStateMachine<AnimTestLocomotion>(AnimTestLocomotion.Idle)
            .State(AnimTestLocomotion.Idle, "Idle", duration: 1f)
            .State(AnimTestLocomotion.Move, "Move", duration: 0.5f)
            .State(AnimTestLocomotion.Jump, "Jump", duration: 1f)
            .State(AnimTestLocomotion.Fall, "Fall", duration: 1f)
            .State(AnimTestLocomotion.Unused, "Unused", duration: 1f)
            .AnyTransition(AnimTestLocomotion.Jump, () => jumpTrigger.Consume(), 0.1f, priority: 10)
            .Transition(AnimTestLocomotion.Idle, AnimTestLocomotion.Move, () => speed > 0.1f, 0.15f)
            .Transition(AnimTestLocomotion.Move, AnimTestLocomotion.Idle, () => speed <= 0.1f, 0.15f)
            .ExitTransition(AnimTestLocomotion.Jump, AnimTestLocomotion.Fall, 0.9f, 0.15f);
        builder.Name = "Locomotion";
        var definition = builder.Build();

        // Static topology validation: Unused unreachable; AnyTransition provides an outgoing edge from every state,
        // so the dead-end check is verified separately on a topology without AnyTransition.
        var validation = definition.ValidateTopology();
        Check(Array.IndexOf(validation.UnreachableStates, AnimTestLocomotion.Unused) >= 0, "Unused must be reported unreachable");
        Check(Array.IndexOf(validation.UnreachableStates, AnimTestLocomotion.Idle) < 0, "Idle must be reachable");
        Check(Array.IndexOf(validation.UnreachableStates, AnimTestLocomotion.Move) < 0, "Move must be reachable");
        Check(Array.IndexOf(validation.UnreachableStates, AnimTestLocomotion.Jump) < 0, "Jump must be reachable via AnyTransition");
        Check(Array.IndexOf(validation.UnreachableStates, AnimTestLocomotion.Fall) < 0, "Fall must be reachable via ExitTransition");
        Check(!validation.IsValid, "topology with unreachable state must be invalid");
        Check(validation.Warnings.Length >= 1, "topology warnings missing");
        bool unusedWarned = false;
        foreach (string warning in validation.Warnings)
            if (warning.Contains("Unused")) unusedWarned = true;
        Check(unusedWarned, "topology warnings must mention Unused");

        var deadEndDefinition = new AnimStateMachine<AnimTestLocomotion>(AnimTestLocomotion.Idle)
            .State(AnimTestLocomotion.Idle, "Idle", duration: 1f)
            .State(AnimTestLocomotion.Move, "Move", duration: 1f)
            .State(AnimTestLocomotion.Fall, "Fall", duration: 1f)
            .Transition(AnimTestLocomotion.Idle, AnimTestLocomotion.Move, () => false)
            .Transition(AnimTestLocomotion.Move, AnimTestLocomotion.Idle, () => false)
            .Transition(AnimTestLocomotion.Move, AnimTestLocomotion.Fall, () => false)
            .Build();
        var deadEndValidation = deadEndDefinition.ValidateTopology();
        Check(deadEndValidation.UnreachableStates.Length == 0, "dead-end topology must have no unreachable states");
        Check(Array.IndexOf(deadEndValidation.DeadEndStates, AnimTestLocomotion.Fall) >= 0,
            "Fall must be reported dead-end");
        Check(Array.IndexOf(deadEndValidation.DeadEndStates, AnimTestLocomotion.Idle) < 0 &&
              Array.IndexOf(deadEndValidation.DeadEndStates, AnimTestLocomotion.Move) < 0,
            "states with outgoing transitions must not be dead-end");

        // Terminal states are exempt from dead-end detection.
        var terminalDefinition = new AnimStateMachine<AnimTestLocomotion>(AnimTestLocomotion.Idle)
            .State(AnimTestLocomotion.Idle, "Idle", duration: 1f)
            .State(AnimTestLocomotion.Fall, "Fall", terminal: true, duration: 1f)
            .Transition(AnimTestLocomotion.Idle, AnimTestLocomotion.Fall, () => speed < 0f)
            .Build();
        var terminalValidation = terminalDefinition.ValidateTopology();
        Check(terminalValidation.IsValid, "terminal state must be exempt from dead-end check");

        // Auto-captured CallerArgumentExpression labels.
        string idleToMoveExpr = null;
        string anyJumpExpr = null;
        string exitExpr = null;
        foreach (var t in definition.Transitions)
        {
            if (t.Kind == AnimTransitionKind.Transition &&
                EqualityComparer<AnimTestLocomotion>.Default.Equals(t.From, AnimTestLocomotion.Idle) &&
                EqualityComparer<AnimTestLocomotion>.Default.Equals(t.To, AnimTestLocomotion.Move))
                idleToMoveExpr = t.ConditionExpr;
            if (t.Kind == AnimTransitionKind.AnyTransition)
                anyJumpExpr = t.ConditionExpr;
            if (t.Kind == AnimTransitionKind.ExitTransition)
                exitExpr = t.ConditionExpr;
        }
        Check(!string.IsNullOrEmpty(idleToMoveExpr) && idleToMoveExpr.Contains("speed > 0.1f"),
            "Idle->Move auto-captured expression mismatch: " + idleToMoveExpr);
        Check(!string.IsNullOrEmpty(anyJumpExpr) && anyJumpExpr.Contains("jumpTrigger.Consume()"),
            "AnyTransition auto-captured expression mismatch: " + anyJumpExpr);
        Check(!string.IsNullOrEmpty(exitExpr) && exitExpr.Contains("normalizedTime >= 0.9"),
            "ExitTransition default expression mismatch: " + exitExpr);

        // Priority: high priority AnyTransition(Jump) wins over low priority Transition(Idle->Move) same frame.
        var instance = new AnimStateMachineInstance<AnimTestLocomotion>(definition);
        speed = 0.5f;
        jumpTrigger.Set();
        bool transitioned = instance.Update(0.016f);
        Check(transitioned && instance.IsInState(AnimTestLocomotion.Jump),
            $"priority mismatch: expected Jump, got {instance.CurrentStateKey}");
        Check(instance.LastFromStateKey == "Idle" && instance.LastToStateKey == "Jump", "last transition keys mismatch");
        Check(instance.LastConditionExpr.Contains("jumpTrigger.Consume()"), "last transition expr mismatch");
        Check(instance.TransitionCount == 1, "transition count must be 1");

        // ExitTransition requires normalized time >= 0.9 (duration 1.0): at 0.5 no transition, at 1.0 transitions once.
        Check(!instance.Update(0.5f) && instance.IsInState(AnimTestLocomotion.Jump), "ExitTransition fired too early");
        Check(instance.Update(0.5f) && instance.IsInState(AnimTestLocomotion.Fall), "ExitTransition must fire at normalized 1.0");
        Check(instance.LastConditionExpr.Contains("normalizedTime >= 0.9"), "exit transition expr mismatch");

        // AnyTransition default canTransitionToSelf = false.
        var selfDefinition = new AnimStateMachine<AnimTestLocomotion>(AnimTestLocomotion.Idle)
            .State(AnimTestLocomotion.Idle, "Idle", duration: 1f)
            .AnyTransition(AnimTestLocomotion.Idle, () => true)
            .Build();
        var selfInstance = new AnimStateMachineInstance<AnimTestLocomotion>(selfDefinition);
        Check(!selfInstance.Update(0.016f), "AnyTransition must not self-transition by default");

        // At most one main transition per Update (prevents oscillation / infinite loops).
        var oscillating = new AnimStateMachine<AnimTestLocomotion>(AnimTestLocomotion.Idle)
            .State(AnimTestLocomotion.Idle, "Idle", duration: 1f)
            .State(AnimTestLocomotion.Move, "Move", duration: 1f)
            .Transition(AnimTestLocomotion.Idle, AnimTestLocomotion.Move, () => true)
            .Transition(AnimTestLocomotion.Move, AnimTestLocomotion.Idle, () => true)
            .Build();
        var oscInstance = new AnimStateMachineInstance<AnimTestLocomotion>(oscillating);
        Check(oscInstance.Update(0.016f) && oscInstance.IsInState(AnimTestLocomotion.Move), "first oscillating transition");
        Check(oscInstance.TransitionCount == 1, "must execute at most one main transition per frame");
        Check(oscInstance.Update(0.016f) && oscInstance.IsInState(AnimTestLocomotion.Idle), "second frame transition");
        Check(oscInstance.TransitionCount == 2, "second frame transition count");

        // AnimTrigger single-frame auto-clear, buffer window, and consumption.
        var fresh = new AnimTrigger();
        Check(!fresh.IsSet && !fresh.Consume(), "default AnimTrigger must be inactive");
        fresh.Set();
        Check(fresh.IsSet, "Set must activate trigger");
        Check(fresh.Consume(), "Consume must return true once");
        Check(!fresh.IsSet && !fresh.Consume(), "Consume must clear trigger");

        var singleFrame = new AnimTrigger();
        singleFrame.Set();
        singleFrame.Tick(0.016f);
        Check(!singleFrame.IsSet, "unconsumed single-frame AnimTrigger must auto-clear after expiry");

        var buffered = new AnimTrigger { BufferSeconds = 0.1f };
        buffered.Set();
        buffered.Tick(0.05f);
        Check(buffered.IsSet, "buffered AnimTrigger must stay valid within buffer window");
        buffered.Tick(0.06f);
        Check(!buffered.IsSet, "buffered AnimTrigger must auto-clear after window expiry");
    }

    // ------------------------------------------------------------------
    // 2. BlendSpace1D: sync markers + dominant-only event filtering + zero alloc
    // ------------------------------------------------------------------

    private static void BlendSpace1D_SyncMarkers_PhaseAlignment_And_DominantOnlyEventFilter()
    {
        var skeleton = CreateTwoBoneSkeleton();

        // Clip A (walk): duration 1.0, root X 0 -> 10, marker LeftFoot at 0.0, event StepL @ 0.5.
        var clipA = new AnimationClip
        {
            Duration = 1.0f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root", JointIndex = 0,
                    TranslationTimes = new[] { 0f, 1f },
                    TranslationValues = new[] { new Vector3(0, 0, 0), new Vector3(10, 0, 0) },
                },
            },
            Events = new[] { new AnimationEvent(0.5f, "StepL") },
        };
        // Clip B (run): duration 0.4, root X 0 -> 4, marker LeftFoot at 0.1, event StepL @ 0.3 (aligned to marker phase).
        var clipB = new AnimationClip
        {
            Duration = 0.4f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root", JointIndex = 0,
                    TranslationTimes = new[] { 0f, 0.4f },
                    TranslationValues = new[] { new Vector3(0, 0, 0), new Vector3(4, 0, 0) },
                },
            },
            Events = new[] { new AnimationEvent(0.3f, "StepL") },
        };

        var blendSpace = new BlendSpace1D(
            new BlendSpace1D.SampleEntry(0f, clipA, 1f, new[] { new SyncMarker("LeftFoot", 0.0f) }),
            new BlendSpace1D.SampleEntry(1f, clipB, 1f, new[] { new SyncMarker("LeftFoot", 0.1f) }));

        int n = skeleton.JointCount;
        var pose = new JointLocalPose[n];
        var scratch = new PoseBuffer(n * 2);
        var blendSpaceTests = new BlendSpace1D(
            new BlendSpace1D.SampleEntry(0.5f, clipB, 1f, new[] { new SyncMarker("LeftFoot", 0.1f) }),
            new BlendSpace1D.SampleEntry(-0.5f, clipA, 1f, new[] { new SyncMarker("LeftFoot", 0.0f) }));
        Check(blendSpaceTests.Count == 2 && blendSpaceTests.Entries[0].Position == -0.5f,
            "BlendSpace1D entries must sort ascending by Position");

        // Parameter 0.25 => weights A=0.75 (leader), B=0.25; normalizedTime 0.5:
        //   leader A time = 0.5 => phase 0.5 within [0, 1] => follower B time = 0.1 + 0.5*0.4 = 0.3 => X=3
        //   blended X = 0.75*5 + 0.25*3 = 4.5 (without sync alignment B time would be 0.2 -> X=2 => 4.25)
        blendSpace.Evaluate(skeleton, 0.25f, 0.5f, pose, scratch);
        Check(MathF.Abs(pose[0].Translation.X - 4.5f) < 1e-3f,
            $"SyncMarker phase alignment mismatch: X={pose[0].Translation.X} (expected 4.5)");

        // Exact sample positions (parameter 0 / 1) and out-of-range clamp.
        blendSpace.Evaluate(skeleton, 0f, 0.5f, pose, scratch);
        Check(MathF.Abs(pose[0].Translation.X - 5f) < 1e-3f, $"parameter=0 sample mismatch: {pose[0].Translation.X}");
        blendSpace.Evaluate(skeleton, 1f, 0.5f, pose, scratch);
        Check(MathF.Abs(pose[0].Translation.X - 2f) < 1e-3f, $"parameter=1 sample mismatch: {pose[0].Translation.X}");
        blendSpace.Evaluate(skeleton, 99f, 0.5f, pose, scratch);
        Check(MathF.Abs(pose[0].Translation.X - 2f) < 1e-3f, "out-of-range parameter must clamp to last sample");
        blendSpace.Evaluate(skeleton, float.NaN, 0.5f, pose, scratch);
        Check(float.IsFinite(pose[0].Translation.X), "NaN parameter must be sanitized");

        // Event filter: DominantOnly -> only leader clip emits (1 event); All -> both calibrated clips emit (2).
        var events = new List<AnimationEvent>();
        blendSpace.EventFilterMode = EventFilterMode.DominantOnly;
        blendSpace.CollectEvents(0.25f, 0.45f, 0.55f, events);
        Check(events.Count == 1 && events[0].Name == "StepL",
            $"DominantOnly must prevent double footstep events, got {events.Count}");
        events.Clear();
        blendSpace.EventFilterMode = EventFilterMode.All;
        blendSpace.CollectEvents(0.25f, 0.45f, 0.55f, events);
        Check(events.Count == 2 && events[0].Name == "StepL" && events[1].Name == "StepL",
            $"EventFilterMode.All must emit both clips, got {events.Count}");
        events.Clear();
        blendSpace.EventFilterMode = EventFilterMode.DominantOnly;
        // Parameter 0.75 => leader is clip B (weight 0.75): normalized 0.70..0.80 maps to B time [0.28, 0.32)
        // which contains StepL @ 0.3 -> exactly 1 event (follower clip A suppressed).
        blendSpace.CollectEvents(0.75f, 0.70f, 0.80f, events);
        Check(events.Count == 1 && events[0].Name == "StepL",
            $"DominantOnly leader-switch emit mismatch, got {events.Count}");

        // Steady-state zero GC for Evaluate.
        blendSpace.Evaluate(skeleton, 0.3f, 0.25f, pose, scratch);
        long allocBefore = GC.GetAllocatedBytesForCurrentThread();
        for (int i = 0; i < 16; ++i)
        {
            blendSpace.Evaluate(skeleton, 0.25f + (i & 3) * 0.1f, 0.1f * i, pose, scratch);
        }
        long allocDelta = GC.GetAllocatedBytesForCurrentThread() - allocBefore;
        Check(allocDelta == 0, $"BlendSpace1D.Evaluate allocated {allocDelta} B (expected 0)");
    }

    // ------------------------------------------------------------------
    // 3. AvatarMask + PoseOps override/additive
    // ------------------------------------------------------------------

    private static void AvatarMask_Compile_BlendPerBone_And_ApplyAdditive_RowVectorSemantics()
    {
        var skeleton = new Skeleton
        {
            ParentIndices = new[] { -1, 0, 1, 0 },
            JointNames = new[] { "Root", "Spine", "Arm", "Leg" },
            BindLocalTranslations = new[]
            {
                Vector3.Zero, new Vector3(0, 1, 0), new Vector3(0.5f, 0, 0), new Vector3(-0.5f, 0, 0),
            },
            BindLocalRotations = new[] { Quaternion.Identity, Quaternion.Identity, Quaternion.Identity, Quaternion.Identity },
            BindLocalScales = new[] { Vector3.One, Vector3.One, Vector3.One, Vector3.One },
            InverseBindMatrices = new[]
            {
                Matrix4x4.Identity,
                Matrix4x4.CreateTranslation(0, -1, 0),
                Matrix4x4.CreateTranslation(-0.5f, -1, 0),
                Matrix4x4.CreateTranslation(0.5f, -1, 0),
            },
        };

        var mask = new AvatarMask().Include("Root", "Arm").IncludeSubtree(skeleton, "Spine");
        float[] weights = mask.Compile(skeleton);
        Check(weights.Length == 4, "compiled mask length mismatch");
        Check(weights[0] == 1f && weights[1] == 1f && weights[2] == 1f && weights[3] == 0f,
            $"AvatarMask compiled weights mismatch: [{string.Join(",", weights)}]");
        Check(ReferenceEquals(weights, mask.Compile(skeleton)), "AvatarMask must cache compiled weights per Skeleton");

        var whitelistOnly = new AvatarMask().Include("Root", "Arm");
        float[] wOnly = whitelistOnly.Compile(skeleton);
        Check(wOnly[0] == 1f && wOnly[1] == 0f && wOnly[2] == 1f && wOnly[3] == 0f,
            "Whitelist-only mask mismatch");

        // BlendPerBone: w = clamp(weight * layerWeight, 0, 1); w==0 fast passthrough.
        int jointCount = skeleton.JointCount;
        var basePose = new JointLocalPose[jointCount];
        var overridePose = new JointLocalPose[jointCount];
        var dst = new JointLocalPose[jointCount];
        var rot90 = Quaternion.CreateFromAxisAngle(Vector3.UnitY, MathF.PI / 2f);
        for (int j = 0; j < jointCount; ++j)
        {
            basePose[j] = new JointLocalPose(new Vector3(j, 0, 0), Quaternion.Identity, Vector3.One);
            overridePose[j] = new JointLocalPose(new Vector3(j + 10, 0, 0), rot90, new Vector3(2, 2, 2));
        }
        PoseOps.BlendPerBone(basePose, overridePose, weights, 0.5f, dst);
        var expectedRot = Quaternion.CreateFromAxisAngle(Vector3.UnitY, MathF.PI / 4f);
        for (int j = 0; j < 3; ++j)
        {
            Check(MathF.Abs(dst[j].Translation.X - (j + 5f)) < 1e-4f, $"BlendPerBone translation mismatch at joint {j}");
            Check(MathF.Abs(dst[j].Scale.X - 1.5f) < 1e-4f, $"BlendPerBone scale mismatch at joint {j}");
            Check(MathF.Abs(Quaternion.Dot(dst[j].Rotation, expectedRot)) > 0.9999f, $"BlendPerBone rotation mismatch at joint {j}");
        }
        Check(dst[3].Translation == basePose[3].Translation && dst[3].Rotation == basePose[3].Rotation &&
              dst[3].Scale == basePose[3].Scale, "BlendPerBone w==0 must pass base pose through bit-exactly");

        PoseOps.BlendPerBone(basePose, overridePose, weights, 0f, dst);
        for (int j = 0; j < jointCount; ++j)
            Check(dst[j].Translation == basePose[j].Translation && dst[j].Rotation == basePose[j].Rotation,
                $"BlendPerBone layerWeight 0 mismatch at joint {j}");

        // ApplyAdditive: T = base + (add - ref) * w; R = Normalize(Slerp(I, add.R * inv(ref.R), w) * base.R);
        // S = base.S * Lerp(1, add.S / ref.S, w) (row-vector convention aligned with SceneTransformMath).
        var baseAdd = new JointLocalPose[]
        {
            new(new Vector3(1, 2, 3), Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 6f), Vector3.One),
        };
        var refAdd = new JointLocalPose[]
        {
            new(new Vector3(0.5f, 0, 0), Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 18f), new Vector3(2, 2, 2)),
        };
        var addPose = new JointLocalPose[]
        {
            new(new Vector3(1.5f, 0, 0), Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 3f), new Vector3(4, 4, 4)),
        };
        var addDst = new JointLocalPose[1];
        PoseOps.ApplyAdditive(baseAdd, addPose, refAdd, 1f, addDst);
        Check(Vector3.Distance(new Vector3(2, 2, 3), addDst[0].Translation) < 1e-4f,
            $"Additive translation mismatch: {addDst[0].Translation}");
        Check(MathF.Abs(addDst[0].Scale.X - 2f) < 1e-4f, $"Additive scale mismatch: {addDst[0].Scale}");
        Matrix4x4 expectedMat = Matrix4x4.CreateFromQuaternion(addPose[0].Rotation) *
                                Matrix4x4.CreateFromQuaternion(Quaternion.Inverse(refAdd[0].Rotation)) *
                                Matrix4x4.CreateFromQuaternion(baseAdd[0].Rotation);
        Check(MatrixClose(expectedMat, Matrix4x4.CreateFromQuaternion(addDst[0].Rotation), 1e-4f),
            "Additive rotation row-vector matrix mismatch");
        Check(IsFiniteQuaternion(addDst[0].Rotation) && MathF.Abs(addDst[0].Rotation.Length() - 1f) < 1e-4f,
            "Additive rotation must remain unit quaternion");

        // Additive with base == ref at weight 1 must reproduce additive pose exactly.
        PoseOps.ApplyAdditive(refAdd, addPose, refAdd, 1f, addDst);
        Check(Vector3.Distance(addPose[0].Translation, addDst[0].Translation) < 1e-4f &&
              Vector3.Distance(addPose[0].Scale, addDst[0].Scale) < 1e-4f &&
              MathF.Abs(Quaternion.Dot(addPose[0].Rotation, addDst[0].Rotation)) > 0.9999f,
            "Additive over reference pose must reproduce additive pose");

        // Half weight linear blend of translation; weight 0 passthrough bit-exact.
        PoseOps.ApplyAdditive(baseAdd, addPose, refAdd, 0.5f, addDst);
        Check(Vector3.Distance(new Vector3(1.5f, 2, 3), addDst[0].Translation) < 1e-4f,
            $"Additive weight 0.5 translation mismatch: {addDst[0].Translation}");
        PoseOps.ApplyAdditive(baseAdd, addPose, refAdd, 0f, addDst);
        Check(addDst[0].Translation == baseAdd[0].Translation && addDst[0].Rotation == baseAdd[0].Rotation &&
              addDst[0].Scale == baseAdd[0].Scale, "Additive weight 0 must pass base pose through bit-exactly");
    }

    // ------------------------------------------------------------------
    // 4. AnimMontage asset codec + MontageSlot sections / blend-out
    // ------------------------------------------------------------------

    private static void MontageAsset_GeneratedCodec_And_MontageSlot_Sections_BlendOut()
    {
        AssetTypeAttribute typeAttr = null;
        foreach (object attribute in typeof(AnimMontage).GetCustomAttributes(typeof(AssetTypeAttribute), false))
            typeAttr = (AssetTypeAttribute)attribute;
        Check(typeAttr != null && typeAttr.Id == "cascaded.animation.montage" && typeAttr.Version == 1 &&
              typeAttr.Extension == ".montage", "AnimMontage AssetType attribute mismatch");

        var codec = GeneratedAssetCodec.Find("cascaded.animation.montage");
        Check(codec != null && codec.Extension == ".montage" && codec.Version == 1,
            "cascaded.animation.montage codec not registered by AssetGenerator");
        var typedCodec = codec as GeneratedAssetCodec<AnimMontage>;
        Check(typedCodec != null, "AnimMontage generated codec type mismatch");

        string clipGuid = AssetMeta.NewGuid();
        var montageAsset = new AnimMontage { Name = "Attack", BlendIn = 0.05f, BlendOut = 0.2f };
        montageAsset.Clip = new AssetRef<AnimationClip>("Characters/Hero/Attack.anim", clipGuid);
        montageAsset.AddSection("Attack1", 0f, 0.3f).AddSection("Attack2", 0.3f, 0.6f);
        montageAsset.AddNotifyState("HitboxActive", 0.1f, 0.4f);
        byte[] encoded = typedCodec.Encode(montageAsset, AssetMeta.NewGuid());
        var decoded = (AnimMontage)GeneratedAssetCodec.Decode(encoded, "Characters/Hero/Attack.montage");
        Check(decoded.Name == "Attack" && decoded.Sections != null && decoded.Sections.Length == 2 &&
              decoded.Sections[1].Name == "Attack2" && decoded.NotifyStates != null &&
              decoded.NotifyStates.Length == 1 && decoded.NotifyStates[0].Name == "HitboxActive" &&
              decoded.Clip.Guid == clipGuid && decoded.Clip.Key == "Characters/Hero/Attack.anim" &&
              MathF.Abs(decoded.BlendOut - 0.2f) < 1e-5f,
            "AnimMontage .montage double-write AssetRef round-trip mismatch");

        // MontageSlot: sections + JumpToSection + auto BlendOut back to base pose.
        var skeleton = CreateTwoBoneSkeleton();
        var rot90 = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 2f);
        var attackClip = MakeRootRotationClip(0.6f, rot90);
        var attack = AnimMontage.CreateCodeFirst("Attack", attackClip, blendIn: 0f, blendOut: 0.2f);
        attack.AddSection("Attack1", 0f, 0.3f).AddSection("Attack2", 0.3f, 0.6f);

        var slot = new MontageSlot("ActionSlot", skeleton);
        var basePose = new JointLocalPose[skeleton.JointCount];
        AnimationSampler.FillBindPose(skeleton, basePose);
        var dst = new JointLocalPose[skeleton.JointCount];

        Check(slot.Play(attack, "Attack1", 1f), "MontageSlot.Play failed");
        Check(slot.IsPlaying && slot.CurrentMontage == attack && slot.CurrentSectionName == "Attack1" &&
              MathF.Abs(slot.CurrentSectionStart) < 1e-5f && MathF.Abs(slot.CurrentSectionEnd - 0.3f) < 1e-5f &&
              MathF.Abs(slot.Weight - 1f) < 1e-5f,
            "MontageSlot initial section/weight mismatch");

        slot.Advance(0.1f);
        Check(MathF.Abs(slot.CurrentTime - 0.1f) < 1e-4f && MathF.Abs(slot.Progress - 0.1f / 0.3f) < 1e-3f,
            "MontageSlot time/progress mismatch");
        Check(slot.JumpToSection("Attack2"), "JumpToSection Attack2 failed");
        Check(slot.CurrentSectionName == "Attack2" && MathF.Abs(slot.CurrentTime - 0.3f) < 1e-5f,
            "JumpToSection did not move to Attack2 start");
        Check(!slot.JumpToSection("MissingSection"), "JumpToSection unknown section must fail");

        slot.Advance(0.15f); // t=0.45, remaining to end = 0.15 < blendOut 0.2 -> weight 0.75
        Check(MathF.Abs(slot.Weight - 0.75f) < 1e-3f, $"auto BlendOut weight mismatch: {slot.Weight}");
        slot.Evaluate(basePose, dst);
        var expected751 = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, 0.75f * MathF.PI / 2f);
        Check(MathF.Abs(Quaternion.Dot(dst[0].Rotation, expected751)) > 0.9995f,
            $"MontageSlot pose blend mismatch at weight 0.75: dot={Quaternion.Dot(dst[0].Rotation, expected751)}");

        slot.Advance(0.05f); // t=0.5, remaining 0.1 -> weight 0.5
        Check(MathF.Abs(slot.Weight - 0.5f) < 1e-3f, $"auto BlendOut weight mismatch at 0.5: {slot.Weight}");
        slot.Advance(0.2f); // reaches section end -> finished, base pose takes over
        Check(!slot.IsPlaying && slot.Weight == 0f, "MontageSlot must finish and zero weight after BlendOut");
        slot.Evaluate(basePose, dst);
        Check(dst[0].Rotation == basePose[0].Rotation && dst[1].Translation == basePose[1].Translation,
            "inactive MontageSlot must pass base pose through bit-exactly");

        // Stop(blendOutSeconds) fades weight on frozen pose then exits.
        Check(slot.Play(attack, "Attack1", 1f), "MontageSlot replay failed");
        slot.Advance(0.05f);
        Check(MathF.Abs(slot.Weight - 1f) < 1e-4f, "replay weight should be 1 (blendIn=0)");
        slot.Stop(0.1f);
        Check(slot.IsPlaying && slot.IsStopping, "Stop(0.1) must enter blend-out state");
        slot.Advance(0.05f);
        Check(MathF.Abs(slot.Weight - 0.5f) < 1e-3f, $"Stop blendOut weight mismatch: {slot.Weight}");
        slot.Advance(0.06f);
        Check(!slot.IsPlaying && slot.Weight == 0f, "Stop blend-out must finish");
        slot.Dispose();
    }

    // ------------------------------------------------------------------
    // 5. AnimNotifyState lifecycle + interrupt must-End contract
    // ------------------------------------------------------------------

    private static void NotifyState_Tick_BeginEnd_And_Interrupt_MustEnd()
    {
        // Standalone tracker lifecycle.
        var tracker = new NotifyStateTracker(4);
        int activeCount = 0;
        float lastProgress = -1f;
        int tickCount = 0;
        var order = new List<string>();
        tracker.Configure(new[] { new AnimNotifyState("HitboxActive", 0.1f, 0.4f) });
        tracker.SetCallbacks(
            name => { activeCount++; order.Add("B:" + name); },
            (name, dt, progress) => { tickCount++; lastProgress = progress; },
            name => { activeCount--; order.Add("E:" + name); });

        tracker.Update(0.05f, 0.05f);
        Check(activeCount == 0 && order.Count == 0, "outside interval must not fire");
        tracker.Update(0.1f, 0.05f);
        Check(activeCount == 1 && order.Count == 1 && order[0] == "B:HitboxActive",
            "entering interval must fire Begin once");
        Check(tickCount >= 1, "entering frame must also fire Tick");
        tracker.Update(0.2f, 0.1f);
        Check(activeCount == 1 && tickCount >= 2 && MathF.Abs(lastProgress - 1f / 3f) < 1e-3f,
            $"Tick progress mismatch: {lastProgress}");
        tracker.Update(0.4f, 0.2f);
        Check(activeCount == 0 && order[order.Count - 1] == "E:HitboxActive", "leaving interval must fire End");

        // Interrupt scenarios through MontageSlot.
        var skeleton = CreateTwoBoneSkeleton();
        var rot90 = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 2f);
        var attack = AnimMontage.CreateCodeFirst("Attack", MakeRootRotationClip(0.6f, rot90), 0f, 0.1f)
            .AddNotifyState("HitboxActive", 0.1f, 0.4f);
        var hit = AnimMontage.CreateCodeFirst("Hit", MakeRootRotationClip(2.0f, Quaternion.Identity), 0f, 0.1f);
        var combo = AnimMontage.CreateCodeFirst("Combo", MakeRootRotationClip(0.6f, rot90), 0f, 0.1f)
            .AddSection("A", 0f, 0.3f)
            .AddSection("B", 0.3f, 0.6f)
            .AddNotifyState("HitboxActive", 0.1f, 0.25f);

        var slot = new MontageSlot("ActionSlot", skeleton);
        var activeHitboxes = 0;
        var beginCount = 0;
        var endCount = 0;
        slot.SetNotifyCallbacks(
            name =>
            {
                if (name == "HitboxActive") activeHitboxes++;
                beginCount++;
            },
            (name, dt, progress) => { },
            name =>
            {
                if (name == "HitboxActive") activeHitboxes--;
                endCount++;
            });

        // Play attack, advance to 0.2s: HitboxActive [0.1, 0.4) active.
        Check(slot.Play(attack, null, 1f), "attack montage play failed");
        float t = 0f;
        while (t < 0.2f - 1e-4f)
        {
            slot.Advance(0.016f);
            t += 0.016f;
        }
        Check(slot.CurrentTime >= 0.1f && slot.CurrentTime < 0.4f, "attack montage should be in HitboxActive window");
        Check(activeHitboxes == 1 && beginCount == 1 && endCount == 0,
            $"expected active HitboxActive at 0.2s: active={activeHitboxes} begin={beginCount} end={endCount}");

        // Interrupt by playing hit montage: must synchronously fire End for old attack state.
        Check(slot.Play(hit, null, 1f), "hit montage play failed");
        Check(activeHitboxes == 0 && endCount == 1,
            $"interrupting Play must immediately fire HitboxActive.End: active={activeHitboxes} end={endCount}");
        Check(slot.CurrentMontage == hit, "slot must switch to hit montage");

        // JumpToSection out of active notify interval must fire End.
        Check(slot.Play(combo, "A", 1f), "combo montage play failed");
        for (int i = 0; i < 13; ++i) slot.Advance(0.016f); // 0.208 in [0.1, 0.25)
        Check(activeHitboxes == 1, $"expected active HitboxActive in section A: {activeHitboxes}");
        Check(slot.JumpToSection("B"), "combo jump to B failed");
        Check(activeHitboxes == 0 && endCount == 2,
            $"JumpToSection out of notify interval must fire End: active={activeHitboxes} end={endCount}");

        // Stop() must fire End.
        Check(slot.Play(combo, "A", 1f), "combo replay failed");
        for (int i = 0; i < 13; ++i) slot.Advance(0.016f);
        Check(activeHitboxes == 1, "expected active HitboxActive before Stop");
        slot.Stop(0f);
        Check(activeHitboxes == 0 && endCount == 3 && !slot.IsPlaying,
            $"Stop must fire End: active={activeHitboxes} end={endCount}");

        // Dispose (character destroy) must fire End.
        Check(slot.Play(combo, "A", 1f), "combo replay before dispose failed");
        for (int i = 0; i < 13; ++i) slot.Advance(0.016f);
        Check(activeHitboxes == 1, "expected active HitboxActive before Dispose");
        slot.Dispose();
        Check(activeHitboxes == 0 && endCount == 4,
            $"Dispose must fire End: active={activeHitboxes} end={endCount}");
        Check(!slot.Play(attack, null, 1f), "disposed slot must reject Play");
    }

    // ------------------------------------------------------------------
    // 6. Inertializer: quintic decay, interrupts, unit quats, zero alloc
    // ------------------------------------------------------------------

    private static void Inertializer_QuinticDecay_HighFrequencyInterrupts_UnitQuaternions_ZeroAlloc()
    {
        var skeleton = CreateTwoBoneSkeleton();
        int n = skeleton.JointCount;
        var rot90 = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 2f);

        var poseA = new JointLocalPose[n];
        AnimationSampler.FillBindPose(skeleton, poseA);
        poseA[0] = new JointLocalPose(Vector3.Zero, rot90, Vector3.One);
        var poseB = new JointLocalPose[n];
        AnimationSampler.FillBindPose(skeleton, poseB);
        var output = new JointLocalPose[n];

        var inertializer = new Inertializer();
        inertializer.EnsureCapacity(n);

        // Warm two frames at poseA to establish previous output/velocity.
        inertializer.Update(poseA, 0.016f, output);
        inertializer.Update(poseA, 0.016f, output);
        Check(!inertializer.IsActive, "idle inertializer must be inactive");
        Check(Quaternion.Dot(output[0].Rotation, rot90) > 0.9999f, "idle output must equal target");

        // Request 0.18s transition to poseB.
        inertializer.Request(0.18f);
        inertializer.Update(poseB, 0.016f, output);
        Check(inertializer.IsActive && MathF.Abs(inertializer.Duration - 0.18f) < 1e-4f,
            $"inertializer duration mismatch: active={inertializer.IsActive} duration={inertializer.Duration}");
        float firstAngle = SignedAngleZ(output[0].Rotation);
        Check(firstAngle > 1.0f && firstAngle < MathF.PI / 2f,
            $"first inertialized frame should stay near old pose: angle={firstAngle}");

        // Decay loop: zero GC, finite unit quaternions, monotonic angle decay.
        float lastAngle = firstAngle;
        bool finiteOk = true;
        bool unitOk = true;
        bool monotonicOk = true;
        int steps = 0;
        long allocBefore = GC.GetAllocatedBytesForCurrentThread();
        while (inertializer.IsActive && steps < 128)
        {
            inertializer.Update(poseB, 0.016f, output);
            steps++;
            for (int j = 0; j < n; ++j)
            {
                Quaternion q = output[j].Rotation;
                if (!IsFiniteQuaternion(q)) finiteOk = false;
                float len = q.Length();
                if (!(MathF.Abs(len - 1f) <= 1e-4f)) unitOk = false;
            }
            float angle = SignedAngleZ(output[0].Rotation);
            if (angle > lastAngle + 1e-3f) monotonicOk = false;
            lastAngle = angle;
        }
        long allocDelta = GC.GetAllocatedBytesForCurrentThread() - allocBefore;
        Check(allocDelta == 0, $"inertializer decay allocated {allocDelta} B (expected 0)");
        Check(!inertializer.IsActive && steps < 128, "inertializer must finish within 0.18s");
        Check(finiteOk && unitOk && monotonicOk, $"inertializer invariants failed: finite={finiteOk} unit={unitOk} monotonic={monotonicOk}");
        Check(lastAngle < 1e-3f && Quaternion.Dot(output[0].Rotation, poseB[0].Rotation) > 0.9999f,
            $"inertializer should converge to target pose: finalAngle={lastAngle}");

        // High-frequency consecutive interrupts: still single active layer, zero alloc, valid quats.
        inertializer.Reset();
        inertializer.Update(poseA, 0.016f, output);
        inertializer.Update(poseA, 0.016f, output);
        inertializer.Request(0.24f);
        inertializer.Update(poseB, 0.016f, output);
        inertializer.Update(poseB, 0.016f, output);
        inertializer.Update(poseB, 0.016f, output);

        finiteOk = true;
        unitOk = true;
        long interruptAllocBefore = GC.GetAllocatedBytesForCurrentThread();
        for (int i = 0; i < 24; ++i)
        {
            if (i == 3) inertializer.Request(0.08f);
            if (i == 9) inertializer.Request(0.05f);
            if (i == 15) inertializer.Request(0.12f);
            inertializer.Update(i % 2 == 0 ? poseA : poseB, 0.016f, output);
            for (int j = 0; j < n; ++j)
            {
                Quaternion q = output[j].Rotation;
                if (!IsFiniteQuaternion(q)) finiteOk = false;
                if (!(MathF.Abs(q.Length() - 1f) <= 1e-4f)) unitOk = false;
            }
        }
        long interruptAlloc = GC.GetAllocatedBytesForCurrentThread() - interruptAllocBefore;
        Check(interruptAlloc == 0, $"interrupted inertializer allocated {interruptAlloc} B (expected 0)");
        Check(finiteOk && unitOk, "interrupted inertializer produced invalid quaternions");
        Check(inertializer.TransitionCount >= 4, $"expected >=4 transitions, got {inertializer.TransitionCount}");

        // Settle on final target.
        for (int i = 0; i < 40; ++i) inertializer.Update(poseB, 0.016f, output);
        Check(!inertializer.IsActive && Quaternion.Dot(output[0].Rotation, poseB[0].Rotation) > 0.9999f,
            "inertializer must settle on final target after interrupts");

        // Overshoot protection: when x0·v0 < 0 the effective duration is clamped to min(d, -5*x0/v0).
        inertializer.Reset();
        var poseC = new JointLocalPose[n];
        AnimationSampler.FillBindPose(skeleton, poseC);
        var poseD = new JointLocalPose[n];
        AnimationSampler.FillBindPose(skeleton, poseD);
        poseD[0] = new JointLocalPose(Vector3.Zero, Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 4f), Vector3.One);
        var poseE = new JointLocalPose[n];
        AnimationSampler.FillBindPose(skeleton, poseE);
        poseE[0] = new JointLocalPose(Vector3.Zero, Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 3f), Vector3.One);
        inertializer.Update(poseC, 0.016f, output);
        inertializer.Update(poseD, 0.016f, output); // moving in +Z direction establishes clamped positive velocity (20 rad/s)
        Check(SignedAngleZ(output[0].Rotation) > 0.5f, "velocity setup failed");
        inertializer.Request(0.3f);
        // Target ahead (60°) of previous output (45°): x0 = -15°, v0 = +20 rad/s => opposing => clamp duration to 2.5*|x0|/v0 (strictly overshoot-free for a0=0 quintic).
        inertializer.Update(poseE, 0.016f, output);
        float expectedClamped = 2.5f * 0.2617994f / 20f; // ~0.03272s < requested 0.3s
        Check(inertializer.IsActive && inertializer.Duration < 0.3f &&
              MathF.Abs(inertializer.Duration - expectedClamped) < 2e-3f,
            $"x0·v0 < 0 must clamp effective duration: {inertializer.Duration} vs {expectedClamped}");
        bool overshootOk = true;
        for (int i = 0; i < 40; ++i)
        {
            float angle = SignedAngleZ(output[0].Rotation);
            if (angle < MathF.PI / 4f - 0.005f || angle > MathF.PI / 3f + 0.005f) overshootOk = false;
            inertializer.Update(poseE, 0.016f, output);
        }
        Check(overshootOk, "clamped inertializer must not overshoot wildly beyond [old, new] angle bounds");
        Check(!inertializer.IsActive && MathF.Abs(SignedAngleZ(output[0].Rotation) - MathF.PI / 3f) < 1e-3f,
            "overshoot-protected inertializer must still converge to target");
    }

    // ------------------------------------------------------------------
    // 7. TwoBoneIK analytical ground truth + LookAt clamp
    // ------------------------------------------------------------------

    private static void TwoBoneIK_Reachable_Unreachable_And_LookAt_Clamp()
    {
        var chain = CreateThreeBoneChainSkeleton();
        int n = chain.JointCount;
        var local = new JointLocalPose[n];
        AnimationSampler.FillBindPose(chain, local);

        var worlds = new Matrix4x4[n];
        var skins = new Matrix4x4[n];
        SkeletonPoseEvaluator.EvaluateComponentSpace(chain, local, worlds);
        SkeletonPoseEvaluator.ComputeSkinMatricesFromComponentSpace(chain, worlds, skins);
        Check(Vector3.Distance(new Vector3(0, 2, 0), worlds[2].Translation) < 1e-5f,
            $"bind chain endpoint mismatch: {worlds[2].Translation}");

        // Split FK APIs must match the fused EvaluateForwardKinematics exactly.
        var worldsFused = new Matrix4x4[n];
        var skinsFused = new Matrix4x4[n];
        SkeletonPoseEvaluator.EvaluateForwardKinematics(chain, local, worldsFused, skinsFused);
        for (int j = 0; j < n; ++j)
        {
            Check(worlds[j] == worldsFused[j] && skins[j] == skinsFused[j],
                $"split component-space FK mismatch at joint {j}");
        }

        // Reachable target: total length 2.0, target (0, 1.2, 0.8) => |target| = sqrt(2.08) ~= 1.4422.
        var target = new Vector3(0, 1.2f, 0.8f);
        var pole = new Vector3(0.5f, 0.5f, 1.0f);
        bool solved = TwoBoneIK.Solve(chain, worlds, 0, 1, 2, target, pole, 1f);
        Check(solved, "TwoBoneIK.Solve reachable target returned false");
        Check(AllMatricesFinite(worlds), "TwoBoneIK reachable produced non-finite matrices");
        float endError = Vector3.Distance(target, worlds[2].Translation);
        Check(endError < 1e-3f, $"TwoBoneIK endpoint error too large: {endError}");
        Check(MathF.Abs(Vector3.Distance(worlds[0].Translation, worlds[1].Translation) - 1f) < 1e-4f,
            "TwoBoneIK upper bone length changed");
        Check(MathF.Abs(Vector3.Distance(worlds[1].Translation, worlds[2].Translation) - 1f) < 1e-4f,
            "TwoBoneIK lower bone length changed");
        Check(worlds[1].Translation.Z > 0.05f, $"pole vector should bend knee towards +Z: knee={worlds[1].Translation}");

        // Unreachable target (0, 10, 0): straighten along target direction with safe clamp, no NaN.
        var worldsFar = new Matrix4x4[n];
        var skinsFar = new Matrix4x4[n];
        SkeletonPoseEvaluator.EvaluateForwardKinematics(chain, local, worldsFar, skinsFar);
        bool solvedFar = TwoBoneIK.Solve(chain, worldsFar, 0, 1, 2, new Vector3(0, 10, 0), new Vector3(1, 0, 0), 1f);
        Check(solvedFar && AllMatricesFinite(worldsFar), "TwoBoneIK unreachable produced non-finite matrices");
        Vector3 farDir = Vector3.Normalize(worldsFar[2].Translation - worldsFar[0].Translation);
        Check(farDir.Y > 0.9999f && MathF.Abs(farDir.X) < 1e-3f && MathF.Abs(farDir.Z) < 1e-3f,
            $"unreachable target must straighten along target direction: {farDir}");
        float farReach = Vector3.Distance(worldsFar[0].Translation, worldsFar[2].Translation);
        Check(farReach <= 2f && MathF.Abs(farReach - 2f) < 2e-2f, $"unreachable reach length mismatch: {farReach}");
        Check(MathF.Abs(Vector3.Distance(worldsFar[0].Translation, worldsFar[1].Translation) - 1f) < 1e-4f &&
              MathF.Abs(Vector3.Distance(worldsFar[1].Translation, worldsFar[2].Translation) - 1f) < 1e-4f,
            "TwoBoneIK unreachable must preserve bone lengths");

        // Degenerate singular cases: coincident target/pole and collinear anti-parallel chain.
        var worldsDegen = new Matrix4x4[n];
        SkeletonPoseEvaluator.EvaluateForwardKinematics(chain, local, worldsDegen, new Matrix4x4[n]);
        Check(TwoBoneIK.Solve(chain, worldsDegen, 0, 1, 2, worldsDegen[0].Translation, worldsDegen[0].Translation, 1f) &&
              AllMatricesFinite(worldsDegen), "TwoBoneIK coincident target/pole must remain finite");

        var worldsAnti = new Matrix4x4[n];
        SkeletonPoseEvaluator.EvaluateForwardKinematics(chain, local, worldsAnti, new Matrix4x4[n]);
        Check(TwoBoneIK.Solve(chain, worldsAnti, 0, 1, 2, new Vector3(0, -10, 0), new Vector3(0, -1, 0), 1f) &&
              AllMatricesFinite(worldsAnti), "TwoBoneIK collinear anti-parallel pole must remain finite");
        Check(MathF.Abs(Vector3.Distance(worldsAnti[0].Translation, worldsAnti[1].Translation) - 1f) < 1e-4f &&
              MathF.Abs(Vector3.Distance(worldsAnti[1].Translation, worldsAnti[2].Translation) - 1f) < 1e-4f,
            "TwoBoneIK anti-parallel case must preserve bone lengths");

        // LookAtSolver: root forward (0,0,1) -> target +X (90° away), maxAngle 30° => clamped exactly 30°.
        var lookSkeleton = new Skeleton
        {
            ParentIndices = new[] { -1, 0, -1 },
            JointNames = new[] { "Head", "Pointer", "OtherRoot" },
            BindLocalTranslations = new[] { Vector3.Zero, new Vector3(0, 0, 2), new Vector3(0, 0, 5) },
            BindLocalRotations = new[] { Quaternion.Identity, Quaternion.Identity, Quaternion.Identity },
            BindLocalScales = new[] { Vector3.One, Vector3.One, Vector3.One },
            InverseBindMatrices = new[]
            {
                Matrix4x4.Identity,
                Matrix4x4.CreateTranslation(0, 0, -2),
                Matrix4x4.CreateTranslation(0, 0, -5),
            },
        };
        int ln = lookSkeleton.JointCount;
        var lookLocal = new JointLocalPose[ln];
        AnimationSampler.FillBindPose(lookSkeleton, lookLocal);
        var lookWorlds = new Matrix4x4[ln];
        SkeletonPoseEvaluator.EvaluateComponentSpace(lookSkeleton, lookLocal, lookWorlds);
        Matrix4x4 otherBefore = lookWorlds[2];

        float maxAngle = MathF.PI / 6f; // 30°
        bool lookSolved = LookAtSolver.Solve(lookSkeleton, lookWorlds, 0, new Vector3(5, 0, 0), new Vector3(0, 0, 1), maxAngle, 1f);
        Check(lookSolved && AllMatricesFinite(lookWorlds), "LookAtSolver failed");
        Vector3 forwardAfter = Vector3.Normalize(lookWorlds[1].Translation - lookWorlds[0].Translation);
        Vector3 expected30 = new(MathF.Sin(maxAngle), 0f, MathF.Cos(maxAngle));
        Check(Vector3.Distance(expected30, forwardAfter) < 1e-3f,
            $"LookAt maxAngle clamp mismatch: {forwardAfter} vs {expected30}");
        Check(lookWorlds[2] == otherBefore, "LookAtSolver must leave unrelated bones untouched");
        Check(MathF.Abs(Vector3.Distance(lookWorlds[0].Translation, lookWorlds[1].Translation) - 2f) < 1e-4f,
            "LookAtSolver must preserve child bone length");

        // Weight 0.5 halves the clamped rotation to 15°.
        var lookWorldsHalf = new Matrix4x4[ln];
        SkeletonPoseEvaluator.EvaluateComponentSpace(lookSkeleton, lookLocal, lookWorldsHalf);
        Check(LookAtSolver.Solve(lookSkeleton, lookWorldsHalf, 0, new Vector3(5, 0, 0), new Vector3(0, 0, 1), maxAngle, 0.5f),
            "LookAtSolver weight 0.5 failed");
        Vector3 forwardHalf = Vector3.Normalize(lookWorldsHalf[1].Translation - lookWorldsHalf[0].Translation);
        Vector3 expected15 = new(MathF.Sin(maxAngle * 0.5f), 0f, MathF.Cos(maxAngle * 0.5f));
        Check(Vector3.Distance(expected15, forwardHalf) < 1e-3f,
            $"LookAt weight 0.5 mismatch: {forwardHalf} vs {expected15}");

        // Target within max angle: forward aligns exactly with target direction (20° < 30°).
        float target20 = MathF.PI / 9f;
        var lookWorlds20 = new Matrix4x4[ln];
        SkeletonPoseEvaluator.EvaluateComponentSpace(lookSkeleton, lookLocal, lookWorlds20);
        var dir20 = new Vector3(MathF.Sin(target20), 0f, MathF.Cos(target20));
        Check(LookAtSolver.Solve(lookSkeleton, lookWorlds20, 0, dir20 * 5f, new Vector3(0, 0, 1), maxAngle, 1f),
            "LookAtSolver within-max failed");
        Vector3 forward20 = Vector3.Normalize(lookWorlds20[1].Translation - lookWorlds20[0].Translation);
        Check(Vector3.Distance(dir20, forward20) < 1e-3f,
            $"LookAt within-max must point at target: {forward20} vs {dir20}");
    }

    // ------------------------------------------------------------------
    // 8. Pipeline runtime: BlendSpace base + montage interrupt + Inertializer + zero alloc + on-demand snapshot
    // ------------------------------------------------------------------

    private static void PipelineRuntime_MontageInterrupt_Inertializer_ZeroAllocAndSnapshotOnDemand()
    {
        var skeleton = CreateTwoBoneSkeleton();
        int n = skeleton.JointCount;
        var rot90 = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 2f);
        var rotNeg60 = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, -MathF.PI / 3f);

        float speed = 0f;
        var jumpTrigger = new AnimTrigger();
        var definitionBuilder = new AnimStateMachine<AnimTestLocomotion>(AnimTestLocomotion.Idle)
            .State(AnimTestLocomotion.Idle, "Idle", duration: 1f, clip: MakeRootRotationClip(1f, Quaternion.Identity))
            .State(AnimTestLocomotion.Move, "Move", duration: 1f, clip: MakeRootRotationClip(1f, rot90))
            .State(AnimTestLocomotion.Jump, "Jump", duration: 1f)
            .State(AnimTestLocomotion.Fall, "Fall", duration: 1f)
            .State(AnimTestLocomotion.Unused, "Unused", duration: 1f)
            .AnyTransition(AnimTestLocomotion.Jump, () => jumpTrigger.Consume(), 0.1f, priority: 10)
            .Transition(AnimTestLocomotion.Idle, AnimTestLocomotion.Move, () => speed > 0.1f, 0.15f)
            .Transition(AnimTestLocomotion.Move, AnimTestLocomotion.Idle, () => speed <= 0.1f, 0.15f)
            .ExitTransition(AnimTestLocomotion.Jump, AnimTestLocomotion.Fall, 0.9f, 0.15f);
        definitionBuilder.Name = "RuntimeLocomotion";
        var definition = definitionBuilder.Build();

        // BlendSpace1D base (walking) with sync markers.
        var walkClip = new AnimationClip
        {
            Duration = 1.0f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root", JointIndex = 0,
                    TranslationTimes = new[] { 0f, 1f },
                    TranslationValues = new[] { new Vector3(0, 0, 0), new Vector3(10, 0, 0) },
                },
            },
            Events = new[] { new AnimationEvent(0.5f, "Footstep") },
        };
        var runClip = new AnimationClip
        {
            Duration = 0.4f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root", JointIndex = 0,
                    TranslationTimes = new[] { 0f, 0.4f },
                    TranslationValues = new[] { new Vector3(0, 0, 0), new Vector3(4, 0, 0) },
                },
            },
            Events = new[] { new AnimationEvent(0.3f, "Footstep") },
        };
        var blendSpace = new BlendSpace1D(
            new BlendSpace1D.SampleEntry(0f, walkClip, 1f, new[] { new SyncMarker("LeftFoot", 0f) }),
            new BlendSpace1D.SampleEntry(1f, runClip, 1f, new[] { new SyncMarker("LeftFoot", 0.1f) }));

        var attackClip = MakeRootRotationClip(0.6f, rot90);
        var hitClip = MakeRootRotationClip(2.0f, rotNeg60);
        var attack = AnimMontage.CreateCodeFirst("Attack", attackClip, 0f, 0.1f)
            .AddNotifyState("HitboxActive", 0.1f, 0.4f);
        var hit = AnimMontage.CreateCodeFirst("Hit", hitClip, 0f, 0.1f);

        var runtime = new AnimPipelineRuntime<AnimTestLocomotion>("pipeline_hero", skeleton, definition);
        int activeHitboxes = 0;
        int beginCount = 0;
        int endCount = 0;
        try
        {
            runtime.BlendSpace = blendSpace;
            runtime.BlendSpaceParameter = 0.2f;
            runtime.BlendSpaceLoopDuration = 1f;
            runtime.Montage.SetNotifyCallbacks(
                name => { if (name == "HitboxActive") activeHitboxes++; beginCount++; },
                (name, dt, progress) => { },
                name => { if (name == "HitboxActive") activeHitboxes--; endCount++; });

            int buildsBefore = AnimDebugRegistry.SnapshotBuildCount;

            // State transition Idle -> Move while walking in BlendSpace1D.
            speed = 0.5f;
            runtime.Update(0.016f);
            Check(runtime.StateMachine.CurrentStateKey == "Move", "runtime state machine should transition to Move");
            Check(runtime.LocalPose.Length == n, "runtime local pose length mismatch");

            // Play attack montage and advance to 0.2s => HitboxActive.Begin fired.
            Check(runtime.PlayMontage(attack, null, 1f), "runtime.PlayMontage(attack) failed");
            float t = 0.016f;
            while (t < 0.2f - 1e-4f)
            {
                runtime.Update(0.016f);
                t += 0.016f;
            }
            Check(activeHitboxes == 1 && beginCount == 1 && endCount == 0,
                $"expected HitboxActive active at 0.2s: active={activeHitboxes} begin={beginCount} end={endCount}");

            // Interrupt with hit montage: old HitboxActive.End immediately, then request inertialization 0.18s.
            Check(runtime.PlayMontage(hit, null, 1f), "runtime.PlayMontage(hit) failed");
            Check(activeHitboxes == 0 && endCount == 1,
                $"interrupt must immediately fire End: active={activeHitboxes} end={endCount}");
            runtime.Inertializer.Request(0.18f);
            Check(!runtime.Inertializer.IsActive, "Request must arm pending until the next Update");
            runtime.Update(0.016f);
            Check(runtime.Inertializer.IsActive, "Inertializer must become active on the frame after Request");

            // Advance through 0.18s transition: pose converges smoothly to hit target without NaN/non-unit quats.
            bool finiteOk = true;
            bool unitOk = true;
            int steps = 1;
            while (runtime.Inertializer.IsActive && steps < 64)
            {
                runtime.Update(0.016f);
                steps++;
                for (int j = 0; j < n; ++j)
                {
                    Quaternion q = runtime.LocalPose[j].Rotation;
                    if (!IsFiniteQuaternion(q)) finiteOk = false;
                    if (!(MathF.Abs(q.Length() - 1f) <= 1e-4f)) unitOk = false;
                }
            }
            Check(finiteOk && unitOk, $"inertialized runtime pose invalid: finite={finiteOk} unit={unitOk}");
            Check(!runtime.Inertializer.IsActive && steps < 64, "runtime inertializer should finish within 0.18s");
            Check(Quaternion.Dot(runtime.LocalPose[0].Rotation, rotNeg60) > 0.999f,
                $"runtime pose should converge to hit target: dot={Quaternion.Dot(runtime.LocalPose[0].Rotation, rotNeg60)}");
            Check(AnimDebugRegistry.SnapshotBuildCount == buildsBefore,
                "updates must not build snapshots while monitor closed / CLI not queried");

            // Steady-state zero GC with BlendSpace + Montage active.
            for (int i = 0; i < 4; ++i) runtime.Update(0.016f);
            long steadyBefore = GC.GetAllocatedBytesForCurrentThread();
            for (int i = 0; i < 24; ++i) runtime.Update(0.016f);
            long steadyAlloc = GC.GetAllocatedBytesForCurrentThread() - steadyBefore;
            Check(steadyAlloc == 0, $"runtime steady Update allocated {steadyAlloc} B (expected 0)");

            // Inertializer-driven decay zero GC.
            runtime.Inertializer.Request(0.5f);
            runtime.Update(0.016f);
            Check(runtime.Inertializer.IsActive, "runtime inertializer should become active");
            long decayBefore = GC.GetAllocatedBytesForCurrentThread();
            for (int i = 0; i < 20; ++i) runtime.Update(0.016f);
            long decayAlloc = GC.GetAllocatedBytesForCurrentThread() - decayBefore;
            Check(decayAlloc == 0, $"runtime inertialized decay allocated {decayAlloc} B (expected 0)");
            Check(AnimDebugRegistry.SnapshotBuildCount == buildsBefore,
                "runtime decay must not build snapshots");

            // Snapshot built on demand only after CLI query.
            Check(AnimDebugRegistry.TryGetSnapshot("pipeline_hero", out AnimDebugSnapshot snap) && snap != null,
                "on-demand snapshot failed");
            Check(AnimDebugRegistry.SnapshotBuildCount == buildsBefore + 1, "snapshot build count should increment by 1");
            Check(snap.EntityId == "pipeline_hero" && snap.Nodes.Count == 5, "snapshot entity/nodes mismatch");
        }
        finally
        {
            runtime.Dispose();
        }
        Check(!AnimDebugRegistry.TryGetSnapshot("pipeline_hero", out _), "disposed runtime must unregister provider");
    }

    // ------------------------------------------------------------------
    // 9. anim.inspect JSON/Mermaid + EditorProtocol whitelist / result wrapper
    // ------------------------------------------------------------------

    private static void AnimInspectCommand_Json_Mermaid_And_EditorProtocolWhitelist()
    {
        var skeleton = CreateTwoBoneSkeleton();
        var rot30 = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, MathF.PI / 6f);
        float speed = 0f;
        var jumpTrigger = new AnimTrigger();
        var definitionBuilder = new AnimStateMachine<AnimTestLocomotion>(AnimTestLocomotion.Idle)
            .State(AnimTestLocomotion.Idle, "Idle", duration: 1f, clip: MakeRootRotationClip(1f, Quaternion.Identity))
            .State(AnimTestLocomotion.Move, "Move", duration: 1f, clip: MakeRootRotationClip(1f, rot30))
            .State(AnimTestLocomotion.Jump, "Jump", duration: 1f)
            .State(AnimTestLocomotion.Fall, "Fall", duration: 1f)
            .State(AnimTestLocomotion.Unused, "Unused", duration: 1f)
            .AnyTransition(AnimTestLocomotion.Jump, () => jumpTrigger.Consume(), 0.1f, priority: 10)
            .Transition(AnimTestLocomotion.Idle, AnimTestLocomotion.Move, () => speed > 0.1f, 0.15f)
            .Transition(AnimTestLocomotion.Move, AnimTestLocomotion.Idle, () => speed <= 0.1f, 0.15f)
            .ExitTransition(AnimTestLocomotion.Jump, AnimTestLocomotion.Fall, 0.9f, 0.15f);
        definitionBuilder.Name = "InspectLocomotion";
        var definition = definitionBuilder.Build();

        var runtime = new AnimPipelineRuntime<AnimTestLocomotion>("inspect_hero", skeleton, definition);
        try
        {
            int buildsBefore = AnimDebugRegistry.SnapshotBuildCount;
            speed = 0.5f;
            runtime.Update(0.016f);
            runtime.Update(0.1f);
            runtime.Inertializer.Request(0.2f);
            runtime.Update(0.016f);
            Check(runtime.StateMachine.CurrentStateKey == "Move", "inspect runtime should be in Move state");
            Check(AnimDebugRegistry.SnapshotBuildCount == buildsBefore, "no snapshot before first query");

            // ---- format=json ----
            var jsonResult = EngineCommands.Execute(
                AnimInspectCommand.CommandName,
                "{\"entityId\":\"inspect_hero\",\"format\":\"json\"}");
            Check(jsonResult.Ok, "anim.inspect json failed: " + jsonResult.ErrorCode + " " + jsonResult.ErrorMessage);
            using (var doc = JsonDocument.Parse(jsonResult.ResultJson))
            {
                var root = doc.RootElement;
                Check(root.GetProperty("entityId").GetString() == "inspect_hero", "json entityId mismatch");
                Check(root.GetProperty("currentState").GetString() == "Move", "json currentState mismatch");
                Check(root.GetProperty("currentStateName").GetString() == "Move", "json currentStateName mismatch");
                float progress = root.GetProperty("currentProgress").GetSingle();
                Check(progress > 0f && progress <= 1f, $"json currentProgress out of range: {progress}");
                Check(root.GetProperty("initialState").GetString() == "Idle", "json initialState mismatch");

                var nodeKeys = new HashSet<string>();
                foreach (var node in root.GetProperty("nodes").EnumerateArray())
                    nodeKeys.Add(node.GetProperty("key").GetString());
                foreach (string expected in new[] { "Idle", "Move", "Jump", "Fall", "Unused" })
                    Check(nodeKeys.Contains(expected), "json snapshot missing node " + expected);

                bool foundSpeedExpr = false;
                bool foundAnyExpr = false;
                bool foundExitExpr = false;
                bool foundActiveEdge = false;
                foreach (var edge in root.GetProperty("edges").EnumerateArray())
                {
                    string condition = edge.GetProperty("condition").GetString() ?? string.Empty;
                    string kind = edge.GetProperty("kind").GetString() ?? string.Empty;
                    if (condition.Contains("speed > 0.1f")) foundSpeedExpr = true;
                    if (kind == "any" && condition.Contains("jumpTrigger.Consume()")) foundAnyExpr = true;
                    if (kind == "exit" && condition.Contains("normalizedTime >= 0.9")) foundExitExpr = true;
                    if (edge.GetProperty("active").GetBoolean() &&
                        edge.GetProperty("from").GetString() == "Idle" && edge.GetProperty("to").GetString() == "Move")
                        foundActiveEdge = true;
                }
                Check(foundSpeedExpr && foundAnyExpr && foundExitExpr,
                    $"json edges missing auto-captured conditions: speed={foundSpeedExpr} any={foundAnyExpr} exit={foundExitExpr}");
                Check(foundActiveEdge, "json last transition edge should be marked active");

                var recent = root.GetProperty("recentTransitions");
                Check(recent.GetArrayLength() >= 1, "json recentTransitions empty");
                Check(recent[0].GetProperty("from").GetString() == "Idle" &&
                      recent[0].GetProperty("to").GetString() == "Move", "json recent transition mismatch");
                Check(recent[0].GetProperty("condition").GetString().Contains("speed > 0.1f"),
                    "json recent transition condition mismatch");

                var slot = root.GetProperty("montageSlots")[0];
                Check(slot.GetProperty("slot").GetString() == "DefaultSlot", "json montage slot name mismatch");
                Check(slot.TryGetProperty("weight", out _) && slot.TryGetProperty("active", out _), "json montage slot fields missing");
                Check(root.TryGetProperty("inertializer", out var inertializer) && inertializer.GetProperty("active").GetBoolean(),
                    "json inertializer active flag missing");
                Check(root.GetProperty("layers").GetArrayLength() >= 2, "json layers missing");
                var warnings = root.GetProperty("warnings");
                Check(warnings.GetArrayLength() >= 1, "json topology warnings should report Unused");
                bool foundUnusedWarning = false;
                foreach (var warning in warnings.EnumerateArray())
                    if ((warning.GetString() ?? string.Empty).Contains("Unused")) foundUnusedWarning = true;
                Check(foundUnusedWarning, "json warnings should mention Unused");
            }
            Check(AnimDebugRegistry.SnapshotBuildCount == buildsBefore + 1, "json query should build snapshot once");

            // ---- format=mermaid (must be valid JSON string via SuccessObject) ----
            var mermaidResult = EngineCommands.Execute(
                AnimInspectCommand.CommandName,
                "{\"entityId\":\"inspect_hero\",\"format\":\"mermaid\"}");
            Check(mermaidResult.Ok, "anim.inspect mermaid failed: " + mermaidResult.ErrorMessage);
            Check(mermaidResult.ResultJson.Length >= 2 && mermaidResult.ResultJson[0] == '"',
                "mermaid result must be a JSON string literal");
            string mermaid = JsonSerializer.Deserialize<string>(mermaidResult.ResultJson);
            Check(mermaid != null && mermaid.StartsWith("stateDiagram-v2", StringComparison.Ordinal),
                "mermaid must start with stateDiagram-v2");
            Check(mermaid.Contains("[*] --> Idle"), "mermaid missing initial state arrow");
            Check(mermaid.Contains("Idle --> Move") && mermaid.Contains("speed > 0.1f"), "mermaid missing Idle->Move edge/condition");
            Check(mermaid.Contains("AnyState --> Jump") && mermaid.Contains("jumpTrigger.Consume()"), "mermaid missing AnyTransition edge");
            Check(mermaid.Contains("Jump --> Fall"), "mermaid missing ExitTransition edge");
            Check(mermaid.Contains("state \"Unused\" as Unused"), "mermaid missing declared state Unused");
            using (var mdoc = JsonDocument.Parse(mermaidResult.ResultJson))
                Check(mdoc.RootElement.ValueKind == JsonValueKind.String, "mermaid result must parse as JSON string");

            // ---- entityId omitted (single registered runtime) and error cases ----
            var noEntity = EngineCommands.Execute(AnimInspectCommand.CommandName, "{\"format\":\"json\"}");
            Check(noEntity.Ok, "anim.inspect without entityId failed: " + noEntity.ErrorMessage);
            using (var ndoc = JsonDocument.Parse(noEntity.ResultJson))
                Check(ndoc.RootElement.GetProperty("entityId").GetString() == "inspect_hero",
                    "single-runtime snapshot must be returned directly when entityId omitted");

            var badFormat = EngineCommands.Execute(AnimInspectCommand.CommandName, "{\"format\":\"xml\"}");
            Check(!badFormat.Ok && badFormat.ErrorCode == "E_CMD_INVALID_ARGS", "invalid format must be rejected");
            var missingEntity = EngineCommands.Execute(AnimInspectCommand.CommandName, "{\"entityId\":\"ghost\"}");
            Check(!missingEntity.Ok && missingEntity.ErrorCode == "E_ANIM_ENTITY_NOT_FOUND",
                "unknown entity must return E_ANIM_ENTITY_NOT_FOUND");

            // ---- EditorProtocol non-object-scoped whitelist + result wrapper ----
            bool parsed = EditorProtocol.TryParse(
                "{\"type\":\"command\",\"requestId\":7,\"command\":\"anim-inspect\",\"args\":{\"entityId\":\"inspect_hero\",\"format\":\"mermaid\"}}",
                out EditorInbound inbound, out int requestId, out string errCode, out string errMsg);
            Check(parsed && inbound != null && inbound.Command != null && requestId == 7,
                $"EditorProtocol anim-inspect parse failed: {errCode} {errMsg}");
            Check(inbound.Command.Name == "anim-inspect" && inbound.Command.AnimEntityId == "inspect_hero" &&
                  inbound.Command.AnimFormat == "mermaid", "EditorProtocol anim-inspect args mismatch");
            Check(EditorProtocol.TryParse(
                "{\"type\":\"command\",\"requestId\":8,\"command\":\"anim-inspect\"}",
                out EditorInbound inboundDefault, out _, out _, out _) &&
                inboundDefault.Command.AnimEntityId == string.Empty && inboundDefault.Command.AnimFormat == "json",
                "EditorProtocol anim-inspect defaults mismatch");
            Check(!EditorProtocol.TryParse(
                "{\"type\":\"command\",\"requestId\":9,\"command\":\"anim-inspect\",\"args\":{\"format\":\"xml\"}}",
                out _, out _, out string badCode, out _) && badCode == EditorProtocol.ErrorInvalidArg,
                "EditorProtocol anim-inspect invalid format must return E_INVALID_ARG");

            string built = EditorProtocol.BuildAnimInspectResult(5, true, mermaidResult.ResultJson, string.Empty, string.Empty);
            using (var bdoc = JsonDocument.Parse(built))
            {
                var root = bdoc.RootElement;
                Check(root.GetProperty("type").GetString() == "result" && root.GetProperty("requestId").GetInt32() == 5 &&
                      root.GetProperty("ok").GetBoolean() && root.GetProperty("value").ValueKind == JsonValueKind.String,
                    "EditorProtocol.BuildAnimInspectResult wrapper mismatch");
                Check((root.GetProperty("value").GetString() ?? string.Empty).StartsWith("stateDiagram-v2"),
                    "EditorProtocol parser wrapper lost mermaid text");
            }
            string errBuilt = EditorProtocol.BuildAnimInspectResult(6, false, "null", "E_ANIM_ENTITY_NOT_FOUND", "missing");
            using (var edoc = JsonDocument.Parse(errBuilt))
            {
                var root = edoc.RootElement;
                Check(root.GetProperty("ok").GetBoolean() == false &&
                      root.GetProperty("error").GetProperty("code").GetString() == "E_ANIM_ENTITY_NOT_FOUND",
                    "EditorProtocol error wrapper mismatch");
            }
        }
        finally
        {
            runtime.Dispose();
        }
        Check(AnimDebugRegistry.ProviderCount == 0 || !AnimDebugRegistry.TryGetSnapshot("inspect_hero", out _),
            "inspect runtime should unregister on dispose");
    }

    // ------------------------------------------------------------------
    // 10. Adversarial & Dual-Review Regressions + PKG-02 .montage Prune
    // ------------------------------------------------------------------

    private static void ReviewRegressions_BlendSpace_Inertializer_Montage_Mermaid_Registry_And_Pkg02Prune()
    {
        var skeleton = CreateTwoBoneSkeleton();

        // 10a. BlendSpace1D: EventFilterMode.All cross-marker & cross-loop monotonic events + duplicate marker names.
        var leaderClip = new AnimationClip
        {
            Duration = 1.0f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root",
                    JointIndex = 0,
                    TranslationTimes = new[] { 0f, 1f },
                    TranslationValues = new[] { Vector3.Zero, new Vector3(1f, 0f, 0f) },
                },
            },
        };
        var followerClip = new AnimationClip
        {
            Duration = 1.0f,
            Tracks = new[]
            {
                new AnimationJointTrack
                {
                    JointName = "Root",
                    JointIndex = 0,
                    TranslationTimes = new[] { 0f, 1f },
                    TranslationValues = new[] { Vector3.Zero, new Vector3(1f, 0f, 0f) },
                },
            },
            Events = new[]
            {
                new AnimationEvent(0.10f, "FollowerMid"),
                new AnimationEvent(0.40f, "FollowerFootL"),
            },
        };
        var bs = new BlendSpace1D(
            new BlendSpace1D.SampleEntry(0f, leaderClip, 1f, new[] { new SyncMarker("Foot", 0.20f) }),
            new BlendSpace1D.SampleEntry(1f, followerClip, 1f, new[] { new SyncMarker("Foot", 0.40f) }))
        {
            EventFilterMode = EventFilterMode.All,
        };
        var evs = new List<AnimationEvent>(8);
        // Cross marker 0.15 -> 0.25 on leader (weight 0.7 -> leader) must fire FollowerFootL@0.40 once.
        bs.CollectEvents(0.3f, 0.15f, 0.25f, evs);
        Check(evs.Count == 1 && evs[0].Name == "FollowerFootL",
            $"cross-marker follower event dropped: count={evs.Count}");
        // Cross loop 0.95 -> 1.05 on leader (follower moves 0.15 -> 0.25, no event in [0.15, 0.25)) must NOT double-fire.
        evs.Clear();
        bs.CollectEvents(0.3f, 0.95f, 1.05f, evs);
        Check(evs.Count == 0, $"cross-loop follower events spuriously fired: count={evs.Count}");

        // Duplicate marker names: leader [0.1, 0.6], follower [0.2, 0.7] must map 0.59->~0.69 and 0.61->~0.71 continuously.
        var bsDup = new BlendSpace1D(
            new BlendSpace1D.SampleEntry(0f, leaderClip, 1f, new[] { new SyncMarker("Step", 0.10f), new SyncMarker("Step", 0.60f) }),
            new BlendSpace1D.SampleEntry(1f, followerClip, 1f, new[] { new SyncMarker("Step", 0.20f), new SyncMarker("Step", 0.70f) }));
        var pose = new JointLocalPose[skeleton.JointCount];
        var scratch = new PoseBuffer(skeleton.JointCount * 2);
        // Parameter=0.4 => leader=entry0 (weight 0.6), follower=entry1 (weight 0.4).
        // Result X = 0.6*leaderT + 0.4*followerT. At leaderT=0.61, followerT=0.71 => X=0.6*0.61+0.4*0.71=0.65.
        bsDup.Evaluate(skeleton, 0.4f, 0.61f, pose, scratch);
        float expectedX = 0.6f * 0.61f + 0.4f * 0.71f;
        Check(MathF.Abs(pose[0].Translation.X - expectedX) < 1e-2f,
            $"duplicate marker interval jumped: got={pose[0].Translation.X:F4} expected={expectedX:F4}");

        // 10b. Inertializer: overshoot-free bound (-2.5 * x / v) under opposing high velocity.
        var inert = new Inertializer();
        inert.EnsureCapacity(skeleton.JointCount);
        var p0 = new JointLocalPose[skeleton.JointCount];
        var p1 = new JointLocalPose[skeleton.JointCount];
        var pTarget = new JointLocalPose[skeleton.JointCount];
        var pOut = new JointLocalPose[skeleton.JointCount];
        AnimationSampler.FillBindPose(skeleton, p0);
        AnimationSampler.FillBindPose(skeleton, p1);
        AnimationSampler.FillBindPose(skeleton, pTarget);
        p0[0] = new JointLocalPose(new Vector3(2.0f, 0f, 0f), Quaternion.Identity, Vector3.One);
        p1[0] = new JointLocalPose(new Vector3(1.0f, 0f, 0f), Quaternion.Identity, Vector3.One);
        pTarget[0] = new JointLocalPose(Vector3.Zero, Quaternion.Identity, Vector3.One);
        inert.Update(p0, 0.1f, pOut);
        inert.Update(p1, 0.1f, pOut); // v = -10.0, x0 = +1.0
        inert.Request(1.0f);
        float minX = float.PositiveInfinity;
        for (int i = 0; i < 60; ++i)
        {
            inert.Update(pTarget, 0.01f, pOut);
            if (pOut[0].Translation.X < minX) minX = pOut[0].Translation.X;
        }
        Check(minX >= -1e-4f, $"Inertializer overshot past target under opposing velocity: minX={minX:F4}");

        // 10c. MontageSection.RateScale & contiguous same-clip NotifyState continuity.
        var secMontage = AnimMontage.CreateCodeFirst("ComboScale", leaderClip, 0f, 0f)
            .AddSection("Fast", 0f, 0.5f, 2.0f)
            .AddSection("Follow", 0.5f, 1.0f, 1.0f)
            .AddNotifyState("Span", 0.3f, 0.7f);
        int spanBegins = 0, spanEnds = 0;
        using (var slot = new MontageSlot("S", skeleton))
        {
            slot.SetNotifyCallbacks(
                n => { if (n == "Span") spanBegins++; },
                null,
                n => { if (n == "Span") spanEnds++; });
            Check(slot.Play(secMontage, "Fast", 1f), "Fast section play failed");
            slot.Advance(0.20f); // 0.20 * 2.0 = 0.40 -> enters Span [0.3, 0.7)
            Check(MathF.Abs(slot.CurrentTime - 0.40f) < 1e-3f, $"RateScale not honored: t={slot.CurrentTime:F4}");
            Check(spanBegins == 1 && spanEnds == 0, $"Span should begin once: b={spanBegins} e={spanEnds}");
            slot.Advance(0.15f); // 0.05s finishes Fast to 0.5, 0.10s enters Follow to 0.6 -> contiguous, no End+Begin split
            Check(MathF.Abs(slot.CurrentTime - 0.60f) < 1e-3f, $"Contiguous section advance mismatch: t={slot.CurrentTime:F4}");
            Check(spanBegins == 1 && spanEnds == 0,
                $"Contiguous section seam split spanning NotifyState: b={spanBegins} e={spanEnds}");
            slot.Advance(0.15f); // 0.75 -> leaves Span cleanly
            Check(spanBegins == 1 && spanEnds == 1, $"Span should end cleanly at 0.7: b={spanBegins} e={spanEnds}");
        }

        // 10d. Multi-entity Mermaid unique global state IDs + AnimPipelineRuntime same-entityId replace/dispose isolation.
        AnimDebugRegistry.Clear();
        bool moveFlag = false;
        var builder = new AnimStateMachine<AnimTestLocomotion>(AnimTestLocomotion.Idle)
            .State(AnimTestLocomotion.Idle, "Idle")
            .State(AnimTestLocomotion.Move, "Move")
            .Transition(AnimTestLocomotion.Idle, AnimTestLocomotion.Move, () => moveFlag)
            .AnyTransition(AnimTestLocomotion.Move, () => moveFlag);
        builder.Name = "Multi";
        var def = builder.Build();
        var oldRt = new AnimPipelineRuntime<AnimTestLocomotion>("hero-1", skeleton, def);
        var newRt = new AnimPipelineRuntime<AnimTestLocomotion>("hero-1", skeleton, def);
        oldRt.Dispose(); // Must NOT unregister newRt!
        Check(AnimDebugRegistry.TryGetSnapshot("hero-1", out _),
            "old AnimPipelineRuntime.Dispose() unregistered live replacement with same entityId");
        var peerRt = new AnimPipelineRuntime<AnimTestLocomotion>("hero_1", skeleton, def);
        try
        {
            var mRes = EngineCommands.Execute(AnimInspectCommand.CommandName, "{\"format\":\"mermaid\"}");
            Check(mRes.Ok, "multi-entity mermaid failed: " + mRes.ErrorMessage);
            string mermaid = JsonSerializer.Deserialize<string>(mRes.ResultJson) ?? string.Empty;
            var declared = new HashSet<string>(StringComparer.Ordinal);
            foreach (string rawLine in mermaid.Split('\n'))
            {
                string line = rawLine.Trim();
                int asIdx = line.IndexOf(" as ", StringComparison.Ordinal);
                if (line.StartsWith("state ", StringComparison.Ordinal) && asIdx > 0)
                {
                    string tail = line[(asIdx + 4)..].Trim();
                    string id = tail.EndsWith('{') ? tail[..^1].Trim() : tail;
                    Check(declared.Add(id), "duplicate global Mermaid state ID detected: " + id + "\n" + mermaid);
                }
            }
            Check(declared.Count >= 8, $"expected unique entity + state + AnyState IDs, got {declared.Count}");
        }
        finally
        {
            newRt.Dispose();
            peerRt.Dispose();
        }

        // 10e. PKG-02 --prune-assets: .scene -> .montage -> .anim -> .skel closure + unreferenced pruned.
        string repoRoot = AppContext.BaseDirectory;
        while (!string.IsNullOrEmpty(repoRoot) && !System.IO.File.Exists(System.IO.Path.Combine(repoRoot, "Tools", "export_standalone.py")))
            repoRoot = System.IO.Path.GetDirectoryName(repoRoot);
        Check(!string.IsNullOrEmpty(repoRoot), "cannot locate repo root for PKG-02 .montage prune test");
        string tmp = System.IO.Path.Combine(System.IO.Path.GetTempPath(), "cascaded-montage-prune-" + Guid.NewGuid().ToString("N")[..8]);
        try
        {
            string caAssets = System.IO.Path.Combine(tmp, "CAAssets");
            System.IO.Directory.CreateDirectory(System.IO.Path.Combine(caAssets, "Scenes"));
            System.IO.Directory.CreateDirectory(System.IO.Path.Combine(caAssets, "Animations"));
            string skelGuid = Guid.NewGuid().ToString();
            string clipGuid = Guid.NewGuid().ToString();
            string unusedClipGuid = Guid.NewGuid().ToString();
            string montageGuid = Guid.NewGuid().ToString();
            string unusedMontageGuid = Guid.NewGuid().ToString();

            var skel = CreateTwoBoneSkeleton();
            var usedClip = new AnimationClip { Duration = 0.5f, TargetSkeletonGuid = skelGuid };
            var unusedClip = new AnimationClip { Duration = 0.5f };
            System.IO.Directory.CreateDirectory(System.IO.Path.Combine(tmp, "CAResources"));
            System.IO.File.WriteAllText(System.IO.Path.Combine(tmp, "EditorProject.json"),
                "{\"name\":\"MontagePrune\",\"defaultScene\":\"Scenes/Main.scene\"}");
            byte[] skelBytes = skel.Serialize();
            byte[] usedClipBytes = usedClip.Serialize();
            byte[] unusedClipBytes = unusedClip.Serialize();
            System.IO.File.WriteAllBytes(System.IO.Path.Combine(caAssets, "Animations", "Hero.skel"), skelBytes);
            System.IO.File.WriteAllBytes(System.IO.Path.Combine(caAssets, "Animations", "Attack.anim"), usedClipBytes);
            System.IO.File.WriteAllBytes(System.IO.Path.Combine(caAssets, "Animations", "Unused.anim"), unusedClipBytes);
            var dummyHash = new string('a', 64);
            var manifest = new AssetArtifactManifest(new[]
            {
                AssetArtifactEntry.Create(skelGuid, "Animations/Hero.skel", "Models/Hero.glb", "builtin.model", 1, "any",
                    dummyHash, string.Empty, dummyHash, skelBytes.Length),
                AssetArtifactEntry.Create(clipGuid, "Animations/Attack.anim", "Models/Attack.glb", "builtin.model", 1, "any",
                    dummyHash, string.Empty, dummyHash, usedClipBytes.Length),
                AssetArtifactEntry.Create(unusedClipGuid, "Animations/Unused.anim", "Models/Unused.glb", "builtin.model", 1, "any",
                    dummyHash, string.Empty, dummyHash, unusedClipBytes.Length),
            });
            manifest.Save(tmp);
            var usedMontage = new AnimMontage
            {
                Name = "Attack",
                Clip = AssetRef<AnimationClip>.FromKeyAndGuid("Animations/Attack.anim", clipGuid),
            };
            var unusedMontage = new AnimMontage
            {
                Name = "UnusedMontage",
                Clip = AssetRef<AnimationClip>.FromKeyAndGuid("Animations/Unused.anim", unusedClipGuid),
            };
            System.IO.File.WriteAllBytes(System.IO.Path.Combine(caAssets, "Animations", "Attack.montage"),
                AnimMontage.GeneratedCodec.Encode(usedMontage, montageGuid));
            System.IO.File.WriteAllBytes(System.IO.Path.Combine(caAssets, "Animations", "Unused.montage"),
                AnimMontage.GeneratedCodec.Encode(unusedMontage, unusedMontageGuid));
            string sceneJson =
                "{\"formatVersion\":5,\"assetGuid\":\"" + Guid.NewGuid() + "\",\"scene\":{\"name\":\"Main\",\"entities\":[{" +
                "\"id\":\"10000000-0000-4000-8000-000000000001\",\"name\":\"Hero\",\"components\":[{\"type\":\"game.montage_ref\",\"version\":1,\"data\":{" +
                "\"Montage\":{\"guid\":\"" + montageGuid + "\",\"path\":\"Animations/Attack.montage\"}}}]" +
                "}]}}";
            System.IO.File.WriteAllText(System.IO.Path.Combine(caAssets, "Scenes", "Main.scene"), sceneJson);

            string pyCode =
                "import sys, pathlib; sys.path.insert(0, r'" + System.IO.Path.Combine(repoRoot, "Tools") + "'); " +
                "import export_standalone as es; " +
                "keep, seeds, errs = es.compute_reachable_assets(pathlib.Path(r'" + tmp + "'), pathlib.Path(r'" + caAssets + "'), 'Scenes/Main.scene', [], [], ['vulkan']); " +
                "assert not errs, f'errs={errs}'; " +
                "assert 'Animations/Attack.montage' in keep, f'missing montage: {keep}'; " +
                "assert 'Animations/Attack.anim' in keep, f'missing anim: {keep}'; " +
                "assert 'Animations/Hero.skel' in keep, f'missing skel: {keep}'; " +
                "assert 'Animations/Unused.montage' not in keep, f'unused montage leaked: {keep}'; " +
                "assert 'Animations/Unused.anim' not in keep, f'unused anim leaked: {keep}'; " +
                "print('MONTAGE_PRUNE_OK')";
            var psi = new System.Diagnostics.ProcessStartInfo("python", "-B -c \"" + pyCode + "\"")
            {
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                UseShellExecute = false,
                CreateNoWindow = true,
            };
            using var proc = System.Diagnostics.Process.Start(psi);
            string stdout = proc.StandardOutput.ReadToEnd();
            string stderr = proc.StandardError.ReadToEnd();
            Check(proc.WaitForExit(30000) && proc.ExitCode == 0 && stdout.Contains("MONTAGE_PRUNE_OK"),
                $"PKG-02 .montage -> .anim -> .skel prune test failed: rc={proc.ExitCode} out={stdout} err={stderr}");
        }
        finally
        {
            try { if (System.IO.Directory.Exists(tmp)) System.IO.Directory.Delete(tmp, true); } catch { }
        }
    }
}
