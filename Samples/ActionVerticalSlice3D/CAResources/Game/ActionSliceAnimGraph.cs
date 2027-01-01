using System;
using System.Collections.Generic;
using System.Numerics;
using Cascaded.Animation;
using Scripting.Managed.Assets;

namespace Cascaded.Samples.ActionVerticalSlice3D;

/// <summary>Base locomotion states of the vertical slice character (the declarative FSM has exactly four states).</summary>
public enum ActionAnimState
{
    Idle = 0,
    Locomotion = 1,
    Airborne = 2,
    Land = 3,
}

/// <summary>Shared pure-CPU animation contract for the ActionVerticalSlice3D sample (also linked into GameInputTests).</summary>
public static class ActionSliceAnimContract
{
    public const string MachineName = "ActionHeroStateMachine";
    public const string AttackMontageName = "AttackLight";
    public const string DodgeMontageName = "Dodge";
    public const string HitboxNotifyName = "HitboxActive";
    public const string InvulnerableNotifyName = "Invulnerable";
    public const string FootstepEventName = "Footstep";
    public const string LeftFootMarker = "LeftFoot";
    public const string RightFootMarker = "RightFoot";

    public const float AttackDuration = 0.60f;
    public const float AttackHitboxStart = 0.12f;
    public const float AttackHitboxEnd = 0.35f;
    public const float AttackBlendIn = 0.05f;
    public const float AttackBlendOut = 0.12f;

    public const float DodgeDuration = 0.45f;
    public const float DodgeInvulnStart = 0.05f;
    public const float DodgeInvulnEnd = 0.30f;
    public const float DodgeBlendIn = 0.04f;
    public const float DodgeBlendOut = 0.10f;

    public const float InertialBlendSeconds = 0.15f;
    public const float LandDuration = 0.22f;

    public const float WalkDuration = 1.0f;
    public const float RunDuration = 0.6f;

    public const float AnkleHeight = 0.04f;

    public static readonly SyncMarker[] WalkSyncMarkers =
    {
        new SyncMarker(LeftFootMarker, 0.25f),
        new SyncMarker(RightFootMarker, 0.75f),
    };

    public static readonly SyncMarker[] RunSyncMarkers =
    {
        new SyncMarker(LeftFootMarker, 0.15f),
        new SyncMarker(RightFootMarker, 0.45f),
    };

    public static readonly float[] WalkFootstepTimes = { 0.25f, 0.75f };
    public static readonly float[] RunFootstepTimes = { 0.15f, 0.45f };
}

/// <summary>Mutable condition context consumed by the declarative state machine transition closures.</summary>
public sealed class ActionAnimContext
{
    public bool Moving;
    public bool Sprinting;
    public bool Grounded = true;
}

/// <summary>Joint names/order of the 9-joint Hero rig (must match Samples/ActionVerticalSlice3D/build.py).</summary>
public static class ActionSliceSkeleton
{
    public const int JointCount = 9;
    public const int Root = 0;
    public const int Spine = 1;
    public const int Head = 2;
    public const int LeftUpperLeg = 3;
    public const int LeftLowerLeg = 4;
    public const int LeftFoot = 5;
    public const int RightUpperLeg = 6;
    public const int RightLowerLeg = 7;
    public const int RightFoot = 8;

    public static readonly string[] JointNames =
    {
        "Root", "Spine", "Head",
        "LeftUpperLeg", "LeftLowerLeg", "LeftFoot",
        "RightUpperLeg", "RightLowerLeg", "RightFoot",
    };

    public static readonly int[] ParentIndices = { -1, 0, 1, 0, 3, 4, 0, 6, 7 };

    public static readonly Vector3[] BindLocalTranslations =
    {
        new Vector3(0f, 0.10f, 0f),    // Root (pelvis) — capsule centre is the model origin
        new Vector3(0f, 0.32f, 0f),    // Spine
        new Vector3(0f, 0.33f, 0f),    // Head
        new Vector3(-0.14f, -0.06f, 0f), // LeftUpperLeg
        new Vector3(0f, -0.40f, 0f),   // LeftLowerLeg
        new Vector3(0f, -0.42f, 0f),   // LeftFoot (ankle at model y = -0.78)
        new Vector3(0.14f, -0.06f, 0f),  // RightUpperLeg
        new Vector3(0f, -0.40f, 0f),   // RightLowerLeg
        new Vector3(0f, -0.42f, 0f),   // RightFoot
    };

    /// <summary>Reference CPU copy of the Hero skeleton (identical to the imported Hero.skel).</summary>
    public static Skeleton CreateReferenceSkeleton()
    {
        int n = JointCount;
        var bindWorlds = new Matrix4x4[n];
        for (int j = 0; j < n; ++j)
        {
            Matrix4x4 local = Matrix4x4.CreateTranslation(BindLocalTranslations[j]);
            int p = ParentIndices[j];
            bindWorlds[j] = p < 0 ? local : local * bindWorlds[p];
        }
        var ibms = new Matrix4x4[n];
        for (int j = 0; j < n; ++j)
            ibms[j] = Matrix4x4.Invert(bindWorlds[j], out Matrix4x4 inv) ? inv : Matrix4x4.Identity;

        var skeleton = new Skeleton
        {
            ParentIndices = (int[])ParentIndices.Clone(),
            JointNames = (string[])JointNames.Clone(),
            BindLocalTranslations = (Vector3[])BindLocalTranslations.Clone(),
            BindLocalRotations = new Quaternion[n],
            BindLocalScales = new Vector3[n],
            InverseBindMatrices = ibms,
        };
        for (int j = 0; j < n; ++j)
        {
            skeleton.BindLocalRotations[j] = Quaternion.Identity;
            skeleton.BindLocalScales[j] = Vector3.One;
        }
        return skeleton;
    }
}

/// <summary>Declarative FSM, BlendSpace1D assembly, montage definitions and Component-Space foot IK helper.</summary>
public static class ActionSliceAnimGraph
{
    public const string LocomotionWalkClipKey = "Models/.imported/Hero/Walk.anim";
    public const string LocomotionRunClipKey = "Models/.imported/Hero/Run.anim";
    public const string LocomotionJumpClipKey = "Models/.imported/Hero/Jump.anim";
    public const string AttackClipKey = "Models/.imported/Hero/AttackLight.anim";
    public const string DodgeClipKey = "Models/.imported/Hero/Dodge.anim";
    public const string HeroMeshKey = "Models/.imported/Hero/Hero.mesh";
    public const string HeroMaterialKey = "Materials/Hero.mat";

    /// <summary>Builds the immutable four-state locomotion machine (Idle / Locomotion / Airborne / Land).</summary>
    public static AnimStateMachineDefinition<ActionAnimState> BuildStateMachine(
        ActionAnimContext ctx, AnimationClip idleClip = null, AnimationClip jumpClip = null)
    {
        ArgumentNullException.ThrowIfNull(ctx);
        return new AnimStateMachine<ActionAnimState>(ActionAnimState.Idle)
        {
            Name = ActionSliceAnimContract.MachineName,
        }
        .State(ActionAnimState.Idle, "Idle", clip: idleClip)
        .State(ActionAnimState.Locomotion, "Locomotion")
        .State(ActionAnimState.Airborne, "Airborne", clip: jumpClip)
        .State(ActionAnimState.Land, "Land", duration: ActionSliceAnimContract.LandDuration)
        .AnyTransition(ActionAnimState.Airborne, () => !ctx.Grounded, 0.10f, priority: 30)
        .Transition(ActionAnimState.Idle, ActionAnimState.Locomotion, () => ctx.Moving, 0.15f, priority: 10)
        .Transition(ActionAnimState.Locomotion, ActionAnimState.Idle, () => !ctx.Moving, 0.15f, priority: 10)
        .Transition(ActionAnimState.Airborne, ActionAnimState.Land, () => ctx.Grounded, 0.08f, priority: 20)
        .Transition(ActionAnimState.Land, ActionAnimState.Locomotion, () => ctx.Moving, 0.12f, priority: 15)
        .ExitTransition(ActionAnimState.Land, ActionAnimState.Idle, exitNormalizedTime: 0.75f, blendSeconds: 0.12f, priority: 5)
        .Build();
    }

    public static AnimationEvent[] BuildFootstepEvents(float[] times)
    {
        if (times == null || times.Length == 0) return Array.Empty<AnimationEvent>();
        var events = new AnimationEvent[times.Length];
        for (int i = 0; i < times.Length; ++i)
            events[i] = new AnimationEvent(times[i], ActionSliceAnimContract.FootstepEventName);
        return events;
    }

    /// <summary>Explicitly attaches footstep AnimationEvents to Walk/Run clips (never assumes importer-generated events).</summary>
    public static void AssembleLocomotionClips(AnimationClip walkClip, AnimationClip runClip)
    {
        if (walkClip != null) walkClip.Events = BuildFootstepEvents(ActionSliceAnimContract.WalkFootstepTimes);
        if (runClip != null) runClip.Events = BuildFootstepEvents(ActionSliceAnimContract.RunFootstepTimes);
    }

    /// <summary>Walk (0.0) ↔ Run (1.0) 1D blend space with explicit LeftFoot/RightFoot SyncMarkers.</summary>
    public static BlendSpace1D CreateBlendSpace(AnimationClip walkClip, AnimationClip runClip)
    {
        return new BlendSpace1D(
            new BlendSpace1D.SampleEntry(0f, walkClip, 1f, ActionSliceAnimContract.WalkSyncMarkers),
            new BlendSpace1D.SampleEntry(1f, runClip, 1f, ActionSliceAnimContract.RunSyncMarkers))
        {
            EventFilterMode = EventFilterMode.DominantOnly,
        };
    }

    public static float ResolveLocomotionLoopDuration(float gait)
    {
        float g = float.IsFinite(gait) ? Math.Clamp(gait, 0f, 1f) : 0f;
        return ActionSliceAnimContract.WalkDuration +
               (ActionSliceAnimContract.RunDuration - ActionSliceAnimContract.WalkDuration) * g;
    }

    public static AnimMontage CreateAttackMontage(AnimationClip clip)
    {
        float duration = clip != null && clip.Duration > 0f ? clip.Duration : ActionSliceAnimContract.AttackDuration;
        var montage = AnimMontage.CreateCodeFirst(
            ActionSliceAnimContract.AttackMontageName, clip,
            ActionSliceAnimContract.AttackBlendIn, ActionSliceAnimContract.AttackBlendOut);
        montage.AddSection("Attack", 0f, duration);
        montage.AddNotifyState(ActionSliceAnimContract.HitboxNotifyName,
            ActionSliceAnimContract.AttackHitboxStart, ActionSliceAnimContract.AttackHitboxEnd);
        return montage;
    }

    public static AnimMontage CreateDodgeMontage(AnimationClip clip)
    {
        float duration = clip != null && clip.Duration > 0f ? clip.Duration : ActionSliceAnimContract.DodgeDuration;
        var montage = AnimMontage.CreateCodeFirst(
            ActionSliceAnimContract.DodgeMontageName, clip,
            ActionSliceAnimContract.DodgeBlendIn, ActionSliceAnimContract.DodgeBlendOut);
        montage.AddSection("Dodge", 0f, duration);
        montage.AddNotifyState(ActionSliceAnimContract.InvulnerableNotifyName,
            ActionSliceAnimContract.DodgeInvulnStart, ActionSliceAnimContract.DodgeInvulnEnd);
        return montage;
    }
}

/// <summary>
/// Single-pass Component-Space pose evaluation helper:
/// EvaluateComponentSpace → (optional TwoBoneIK.Solve on both legs) → ComputeSkinMatricesFromComponentSpace.
/// </summary>
public static class ActionSliceRig
{
    /// <summary>Result flags of the foot IK pass.</summary>
    public readonly record struct FootIkResult(bool IkApplied, bool LeftSolved, bool RightSolved, float LeftError, float RightError);

    public static FootIkResult EvaluatePoseWithFootIk(
        Skeleton skeleton,
        ReadOnlySpan<JointLocalPose> localPose,
        Span<Matrix4x4> boneModelWorlds,
        Span<Matrix4x4> skinMatrices,
        bool ikEnabled,
        Vector3 leftFootTargetModelSpace,
        Vector3 rightFootTargetModelSpace,
        Vector3 poleModelSpace,
        float weight = 1f)
    {
        ArgumentNullException.ThrowIfNull(skeleton);
        SkeletonPoseEvaluator.EvaluateComponentSpace(skeleton, localPose, boneModelWorlds);

        bool applied = false;
        bool leftSolved = false;
        bool rightSolved = false;
        float leftErr = float.NaN;
        float rightErr = float.NaN;

        if (ikEnabled && weight > 0f && skeleton.JointCount >= ActionSliceSkeleton.JointCount)
        {
            int lUp = skeleton.FindJointIndex(ActionSliceSkeleton.JointNames[ActionSliceSkeleton.LeftUpperLeg]);
            int lLow = skeleton.FindJointIndex(ActionSliceSkeleton.JointNames[ActionSliceSkeleton.LeftLowerLeg]);
            int lFoot = skeleton.FindJointIndex(ActionSliceSkeleton.JointNames[ActionSliceSkeleton.LeftFoot]);
            int rUp = skeleton.FindJointIndex(ActionSliceSkeleton.JointNames[ActionSliceSkeleton.RightUpperLeg]);
            int rLow = skeleton.FindJointIndex(ActionSliceSkeleton.JointNames[ActionSliceSkeleton.RightLowerLeg]);
            int rFoot = skeleton.FindJointIndex(ActionSliceSkeleton.JointNames[ActionSliceSkeleton.RightFoot]);

            if (lUp >= 0 && lLow >= 0 && lFoot >= 0)
            {
                leftSolved = TwoBoneIK.Solve(skeleton, boneModelWorlds, lUp, lLow, lFoot, leftFootTargetModelSpace, poleModelSpace, weight);
                if (leftSolved) leftErr = Vector3.Distance(leftFootTargetModelSpace, boneModelWorlds[lFoot].Translation);
                applied |= leftSolved;
            }
            if (rUp >= 0 && rLow >= 0 && rFoot >= 0)
            {
                rightSolved = TwoBoneIK.Solve(skeleton, boneModelWorlds, rUp, rLow, rFoot, rightFootTargetModelSpace, poleModelSpace, weight);
                if (rightSolved) rightErr = Vector3.Distance(rightFootTargetModelSpace, boneModelWorlds[rFoot].Translation);
                applied |= rightSolved;
            }
        }

        SkeletonPoseEvaluator.ComputeSkinMatricesFromComponentSpace(skeleton, boneModelWorlds, skinMatrices);
        return new FootIkResult(applied, leftSolved, rightSolved, leftErr, rightErr);
    }

    /// <summary>Pole (knee) hint in model space: forward (-Z) and slightly up so knees never flip backwards.</summary>
    public static Vector3 KneePoleModelSpace => new Vector3(0f, 0.15f, -1.0f);

    /// <summary>
    /// 20° slope test plane used by the pure-CPU IK unit test: passes through (0, planeBaseY, 0) and
    /// rises toward -Z (same orientation as the Arena ramp in Arena.scene).
    /// </summary>
    public static Vector3 SlopePointOnPlane(float x, float z, float planeBaseY, float slopeDegrees, float heightOffset = 0f)
    {
        float rad = slopeDegrees * (MathF.PI / 180f);
        float c = MathF.Cos(rad);
        float s = MathF.Sin(rad);
        float y = planeBaseY - z * MathF.Tan(rad);
        return new Vector3(x, y, z) + new Vector3(0f, c, s) * heightOffset;
    }
}
