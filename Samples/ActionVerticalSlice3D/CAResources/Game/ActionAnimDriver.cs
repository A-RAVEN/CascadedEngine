using System;
using System.Collections.Generic;
using System.IO;
using System.Numerics;
using Cascaded.Animation;
using Cascaded.Rendering;
using Scripting.Generated.Bindings.ResourceManagement;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.ActionVerticalSlice3D;

/// <summary>Scene component that carries the montage assets referenced by the hero entity (drives PKG-02 closure).</summary>
[SceneComponent("action.animation_refs", Version = 1)]
public struct ActionAnimationRefs
{
    public const string ComponentId = "action.animation_refs";

    public AssetRef<AnimMontage> AttackMontage;
    public AssetRef<AnimMontage> DodgeMontage;

    public ActionAnimationRefs() { }
}

/// <summary>Runtime animation asset bundle resolved from the hero entity components + content root.</summary>
internal sealed class ActionAnimAssets
{
    public Skeleton Skeleton;
    public AnimationClip Idle;
    public AnimationClip Walk;
    public AnimationClip Run;
    public AnimationClip Jump;
    public AnimationClip Attack;
    public AnimationClip Dodge;
    public AnimMontage AttackMontage;
    public AnimMontage DodgeMontage;
    public string HeroMeshKey = ActionSliceAnimGraph.HeroMeshKey;
    public string HeroMaterialKey = ActionSliceAnimGraph.HeroMaterialKey;
    public string UsedFallback = string.Empty;

    private static readonly AssetRef<PbrMaterial> HeroMaterialRef =
        AssetRef<PbrMaterial>.FromKeyAndGuid(ActionSliceAnimGraph.HeroMaterialKey, null);

    public static AssetRef<PbrMaterial> HeroMaterialAssetRef => HeroMaterialRef;

    public static ActionAnimAssets Load(Scene scene, Entity entity, SceneComponentRegistry registry)
    {
        var db = AssetDatabase.Current;
        string contentRoot = scene?.ContentRoot;
        if (string.IsNullOrWhiteSpace(contentRoot))
            contentRoot = db.Registry.GetResourceRootPath();

        var assets = new ActionAnimAssets();
        var reg = registry ?? SceneComponentRegistry.Active;

        SkinnedMeshRenderer smr = default;
        bool hasSmr = reg != null && entity != null && entity.TryGetComponent(out smr, reg);
        Animator animator = default;
        bool hasAnimator = reg != null && entity != null && entity.TryGetComponent(out animator, reg);
        ActionAnimationRefs refs = default;
        bool hasRefs = reg != null && entity != null && entity.TryGetComponent(out refs, reg);

        AssetRef<Skeleton> skelRef = hasSmr && !smr.Skeleton.IsEmpty
            ? smr.Skeleton
            : AssetRef<Skeleton>.FromKey("Models/.imported/Hero/Skeleton.skel");
        assets.Skeleton = PrepareOrNull<Skeleton>(db, contentRoot, skelRef, "Skeleton");

        AssetRef<AnimationClip> idleRef = hasAnimator && !animator.DefaultClip.IsEmpty
            ? animator.DefaultClip
            : AssetRef<AnimationClip>.FromKey("Models/.imported/Hero/Idle.anim");
        assets.Idle = PrepareOrNull<AnimationClip>(db, contentRoot, idleRef, "Idle");
        assets.Walk = PrepareOrNull<AnimationClip>(db, contentRoot, AssetRef<AnimationClip>.FromKey(ActionSliceAnimGraph.LocomotionWalkClipKey), "Walk");
        assets.Run = PrepareOrNull<AnimationClip>(db, contentRoot, AssetRef<AnimationClip>.FromKey(ActionSliceAnimGraph.LocomotionRunClipKey), "Run");
        assets.Jump = PrepareOrNull<AnimationClip>(db, contentRoot, AssetRef<AnimationClip>.FromKey(ActionSliceAnimGraph.LocomotionJumpClipKey), "Jump");
        assets.Attack = PrepareOrNull<AnimationClip>(db, contentRoot, AssetRef<AnimationClip>.FromKey(ActionSliceAnimGraph.AttackClipKey), "AttackLight");
        assets.Dodge = PrepareOrNull<AnimationClip>(db, contentRoot, AssetRef<AnimationClip>.FromKey(ActionSliceAnimGraph.DodgeClipKey), "Dodge");
        if (assets.Attack == null) assets.Attack = FallbackClip(ActionSliceAnimContract.AttackDuration, "AttackFallback");
        if (assets.Dodge == null) assets.Dodge = FallbackClip(ActionSliceAnimContract.DodgeDuration, "DodgeFallback");

        if (hasRefs && !refs.AttackMontage.IsEmpty)
        {
            assets.AttackMontage = PrepareOrNull<AnimMontage>(db, contentRoot, refs.AttackMontage, "AttackLight.montage");
            if (assets.AttackMontage != null)
            {
                AssetRef<AnimationClip> clipRef = assets.AttackMontage.Clip;
                if (!clipRef.IsEmpty)
                {
                    var clip = PrepareOrNull<AnimationClip>(db, contentRoot, clipRef, "AttackLight.montage.Clip");
                    if (clip != null) assets.Attack = clip;
                }
                assets.AttackMontage.SetCodeClip(assets.Attack);
            }
        }
        if (hasRefs && !refs.DodgeMontage.IsEmpty)
        {
            assets.DodgeMontage = PrepareOrNull<AnimMontage>(db, contentRoot, refs.DodgeMontage, "Dodge.montage");
            if (assets.DodgeMontage != null)
            {
                AssetRef<AnimationClip> clipRef = assets.DodgeMontage.Clip;
                if (!clipRef.IsEmpty)
                {
                    var clip = PrepareOrNull<AnimationClip>(db, contentRoot, clipRef, "Dodge.montage.Clip");
                    if (clip != null) assets.Dodge = clip;
                }
                assets.DodgeMontage.SetCodeClip(assets.Dodge);
            }
        }
        if (assets.AttackMontage == null)
        {
            assets.AttackMontage = ActionSliceAnimGraph.CreateAttackMontage(assets.Attack);
            assets.UsedFallback += "attack-montage;";
        }
        if (assets.DodgeMontage == null)
        {
            assets.DodgeMontage = ActionSliceAnimGraph.CreateDodgeMontage(assets.Dodge);
            assets.UsedFallback += "dodge-montage;";
        }
        if (assets.Idle == null)
        {
            assets.Idle = FallbackClip(1.0f, "IdleFallback");
            assets.UsedFallback += "idle-clip;";
        }
        if (assets.Walk == null)
        {
            assets.Walk = FallbackClip(ActionSliceAnimContract.WalkDuration, "WalkFallback");
            assets.UsedFallback += "walk-clip;";
        }
        if (assets.Run == null)
        {
            assets.Run = FallbackClip(ActionSliceAnimContract.RunDuration, "RunFallback");
            assets.UsedFallback += "run-clip;";
        }
        if (assets.Jump == null)
        {
            assets.Jump = FallbackClip(0.8f, "JumpFallback");
            assets.UsedFallback += "jump-clip;";
        }
        return assets;
    }

    private static T PrepareOrNull<T>(AssetDatabase db, string contentRoot, AssetRef<T> reference, string label) where T : ResourceBase
    {
        if (reference.IsEmpty) return null;
        try
        {
            return db.Prepare<T>(contentRoot, reference);
        }
        catch (Exception ex)
        {
            Console.Error.WriteLine($"[ActionVerticalSlice3D][AnimAssets] Prepare<{typeof(T).Name}>('{label}') failed: {ex.Message}");
            return null;
        }
    }

    private static AnimationClip FallbackClip(float duration, string name)
    {
        var clip = new AnimationClip { Duration = duration, DefaultLoop = true };
        clip.Events = Array.Empty<AnimationEvent>();
        return clip;
    }
}

/// <summary>
/// Code-first animation pipeline driver for the hero: declarative FSM + BlendSpace1D (SyncMarker + footstep
/// events) + AnimMontage/MontageSlot + AnimNotifyState must-End contract + Inertializer + Component-Space
/// TwoBoneIK foot placement, registered into AnimDebugRegistry through AnimPipelineRuntime.
/// The per-update local pose is assembled in-sample from the public ANIM-03 building blocks and evaluated
/// exactly once per update through <see cref="ActionSliceRig.EvaluatePoseWithFootIk"/> (single FK + optional
/// slope TwoBoneIK + single skinning pass); AnimPipelineRuntime.Update is intentionally NOT called.
/// </summary>
internal sealed class ActionAnimDriver : IDisposable
{
    private const int JointCount = ActionSliceSkeleton.JointCount;

    private readonly Skeleton skeleton;
    private readonly ActionAnimAssets assets;
    private readonly PoseBuffer scratch = new(JointCount * 2);
    private readonly List<AnimationEvent> footstepEvents = new(8);
    private readonly JointLocalPose[] localPose = new JointLocalPose[JointCount];
    private readonly JointLocalPose[] basePose = new JointLocalPose[JointCount];
    private readonly JointLocalPose[] preInertialPose = new JointLocalPose[JointCount];
    private readonly Matrix4x4[] boneModelWorlds = new Matrix4x4[JointCount];
    private readonly Matrix4x4[] skinMatrices = new Matrix4x4[JointCount];
    private readonly BlendSpace1D blendSpace;
    private readonly AnimPipelineRuntime<ActionAnimState> runtime;
    private readonly AnimationSamplingCursors stateCursors = new();
    private float blendClock;
    private bool disposed;

    public ActionAnimContext Context { get; } = new();
    public float Gait { get; set; }
    public ActionAnimState CurrentState => runtime.StateMachine.CurrentState;
    public string CurrentStateName => runtime.StateMachine.CurrentStateName;
    public string LastFromStateKey => runtime.StateMachine.LastFromStateKey;
    public string LastToStateKey => runtime.StateMachine.LastToStateKey;
    public int StateTransitionCount => runtime.StateMachine.TransitionCount;
    public bool InertializerActive => runtime.Inertializer.IsActive;
    public float InertializerDuration => runtime.Inertializer.Duration;
    public float InertializerRemaining => runtime.Inertializer.Remaining;
    public float MontageWeight => runtime.Montage.IsPlaying ? runtime.Montage.Weight : 0f;
    public string ActiveMontageName => runtime.Montage.IsPlaying ? (runtime.Montage.CurrentMontage?.Name ?? string.Empty) : string.Empty;
    public bool AttackMontageActive => runtime.Montage.IsPlaying && ReferenceEquals(runtime.Montage.CurrentMontage, assets.AttackMontage);
    public bool DodgeMontageActive => runtime.Montage.IsPlaying && ReferenceEquals(runtime.Montage.CurrentMontage, assets.DodgeMontage);
    public int ActiveHitboxes { get; private set; }
    public int ActiveNotifyStates => runtime.Montage.ActiveNotifyStateCount;
    public bool IkApplied { get; private set; }
    public float IkMaxError { get; private set; }

    public int FootstepCount { get; private set; }
    public int AttackSfxCount { get; private set; }
    public int DodgeSfxCount { get; private set; }
    public int HitboxBeginCount { get; private set; }
    public int HitboxEndCount { get; private set; }
    public int DodgeBeginCount { get; private set; }
    public int DodgeEndCount { get; private set; }
    public int InterruptOnDodgeCount { get; private set; }
    public int ActiveInvulnerableFrames { get; private set; }

    public Action<string> OnFootstep { get; set; }
    public Action OnSwingSfx { get; set; }
    public Action OnDodgeSfx { get; set; }

    public Skeleton Skeleton => skeleton;

    public ActionAnimDriver(string entityId, ActionAnimAssets assets)
    {
        this.assets = assets ?? throw new ArgumentNullException(nameof(assets));
        skeleton = assets.Skeleton ?? throw new InvalidOperationException("Hero skeleton asset is missing.");
        if (skeleton.JointCount != JointCount)
            throw new InvalidOperationException($"Hero skeleton must have {JointCount} joints, got {skeleton.JointCount}.");

        ActionSliceAnimGraph.AssembleLocomotionClips(assets.Walk, assets.Run);
        var definition = ActionSliceAnimGraph.BuildStateMachine(Context);
        blendSpace = ActionSliceAnimGraph.CreateBlendSpace(assets.Walk, assets.Run);

        runtime = new AnimPipelineRuntime<ActionAnimState>(entityId, skeleton, definition);
        runtime.Montage.SetNotifyCallbacks(OnNotifyBegin, OnNotifyTick, OnNotifyEnd);

        // Prime bind pose into the working buffers so preview/first frame never sees zero matrices.
        AnimationSampler.FillBindPose(skeleton, localPose);
        AnimationSampler.FillBindPose(skeleton, basePose);
        AnimationSampler.FillBindPose(skeleton, preInertialPose);
        SkeletonPoseEvaluator.EvaluateComponentSpace(skeleton, localPose, boneModelWorlds);
        SkeletonPoseEvaluator.ComputeSkinMatricesFromComponentSpace(skeleton, boneModelWorlds, skinMatrices);
    }

    public string AttackMontageName => assets.AttackMontage?.Name ?? ActionSliceAnimContract.AttackMontageName;
    public string DodgeMontageName => assets.DodgeMontage?.Name ?? ActionSliceAnimContract.DodgeMontageName;
    public string UsedAssetFallback => assets.UsedFallback;

    private void OnNotifyBegin(string name)
    {
        if (string.Equals(name, ActionSliceAnimContract.HitboxNotifyName, StringComparison.Ordinal))
        {
            ActiveHitboxes++;
            HitboxBeginCount++;
            AttackSfxCount++;
            OnSwingSfx?.Invoke();
        }
        else if (string.Equals(name, ActionSliceAnimContract.InvulnerableNotifyName, StringComparison.Ordinal))
        {
            DodgeBeginCount++;
            ActiveInvulnerableFrames = 1;
            DodgeSfxCount++;
            OnDodgeSfx?.Invoke();
        }
    }

    private void OnNotifyTick(string name, float dt, float progress) { }

    private void OnNotifyEnd(string name)
    {
        if (string.Equals(name, ActionSliceAnimContract.HitboxNotifyName, StringComparison.Ordinal))
        {
            if (ActiveHitboxes > 0) ActiveHitboxes--;
            HitboxEndCount++;
        }
        else if (string.Equals(name, ActionSliceAnimContract.InvulnerableNotifyName, StringComparison.Ordinal))
        {
            DodgeEndCount++;
            ActiveInvulnerableFrames = 0;
        }
    }

    /// <summary>Plays the AttackLight montage; returns true when the slot accepted it.</summary>
    public bool PlayAttack()
    {
        if (disposed || assets.AttackMontage == null) return false;
        bool wasDodge = DodgeMontageActive;
        bool ok = runtime.PlayMontage(assets.AttackMontage, "Attack", 1f);
        if (ok && wasDodge) InterruptOnDodgeCount++;
        if (ok) runtime.Inertializer.Request(ActionSliceAnimContract.InertialBlendSeconds);
        return ok;
    }

    /// <summary>Plays the Dodge montage. If an attack is active its HitboxActive.End is flushed synchronously.</summary>
    public bool PlayDodge()
    {
        if (disposed || assets.DodgeMontage == null) return false;
        bool wasAttackWithHitbox = AttackMontageActive && ActiveHitboxes > 0;
        int beforeEnds = HitboxEndCount;
        bool ok = runtime.PlayMontage(assets.DodgeMontage, "Dodge", 1f);
        if (ok)
        {
            if (wasAttackWithHitbox && HitboxEndCount > beforeEnds) InterruptOnDodgeCount++;
            runtime.Inertializer.Request(ActionSliceAnimContract.InertialBlendSeconds);
        }
        return ok;
    }

    public void CancelMontage()
    {
        if (disposed) return;
        if (runtime.Montage.IsPlaying) runtime.Montage.Stop(0f);
    }

    /// <summary>
    /// Advances one animation frame and evaluates IK + skin matrices in ONE pass.
    /// Local pose only (zero FK / zero skinning here):
    ///   StateMachine.Update → base pose (BlendSpace1D when in Locomotion, else state clip / bind pose)
    ///   → Montage.Advance → Montage.Evaluate → Inertializer.Update → optional root drop.
    /// Then <see cref="ActionSliceRig.EvaluatePoseWithFootIk"/> runs the single
    /// EvaluateComponentSpace → (slope only: TwoBoneIK.Solve ×2) → ComputeSkinMatricesFromComponentSpace pass.
    /// Steady-state zero GC allocation.
    /// </summary>
    public void Update(float deltaSeconds, bool ikEnabled, Vector3 leftFootTarget, Vector3 rightFootTarget, float rootDrop)
    {
        if (disposed) return;
        float dt = float.IsFinite(deltaSeconds) && deltaSeconds > 0f ? deltaSeconds : 0f;

        bool locomotion = runtime.StateMachine.IsInState(ActionAnimState.Locomotion);
        runtime.BlendSpace = locomotion ? blendSpace : null;
        runtime.BlendSpaceParameter = Gait;
        float loop = ActionSliceAnimGraph.ResolveLocomotionLoopDuration(Gait);
        runtime.BlendSpaceLoopDuration = loop;

        float normalized = 0f;
        if (dt > 0f && locomotion)
        {
            float prevNorm = blendClock / loop;
            blendClock += dt;
            float currNorm = blendClock / loop;
            footstepEvents.Clear();
            blendSpace.CollectEvents(Gait, prevNorm, currNorm, footstepEvents);
            for (int i = 0; i < footstepEvents.Count; ++i)
            {
                if (string.Equals(footstepEvents[i].Name, ActionSliceAnimContract.FootstepEventName, StringComparison.Ordinal))
                {
                    FootstepCount++;
                    OnFootstep?.Invoke(footstepEvents[i].Name);
                }
            }
            normalized = currNorm - MathF.Floor(currNorm);
        }
        else
        {
            blendClock += dt;
            float raw = blendClock / loop;
            normalized = raw - MathF.Floor(raw);
        }

        // 1) Local pose only (no FK, no skinning): mirrors the ANIM-03 pipeline stages through public APIs.
        runtime.StateMachine.Update(dt);
        int n = JointCount;
        Span<JointLocalPose> baseSpan = basePose.AsSpan(0, n);
        if (locomotion)
        {
            blendSpace.Evaluate(skeleton, Gait, normalized, baseSpan, scratch);
        }
        else
        {
            AnimationClip clip = runtime.Definition.GetStateClip(runtime.StateMachine.CurrentState);
            if (clip != null)
            {
                float duration = clip.Duration;
                float time = duration > 0f ? runtime.StateMachine.StateTime % duration : runtime.StateMachine.StateTime;
                AnimationSampler.SampleClip(clip, skeleton, time, baseSpan, stateCursors);
            }
            else
            {
                AnimationSampler.FillBindPose(skeleton, baseSpan);
            }
        }
        runtime.Montage.Advance(dt);
        Span<JointLocalPose> preInertial = preInertialPose.AsSpan(0, n);
        runtime.Montage.Evaluate(baseSpan, preInertial);
        runtime.Inertializer.Update(preInertial, dt, localPose.AsSpan(0, n));

        if (ikEnabled && rootDrop > 0f && n > ActionSliceSkeleton.Root)
        {
            JointLocalPose root = localPose[ActionSliceSkeleton.Root];
            localPose[ActionSliceSkeleton.Root] = new JointLocalPose(
                new Vector3(root.Translation.X, root.Translation.Y - rootDrop, root.Translation.Z),
                root.Rotation, root.Scale);
        }

        // 2) The single FK (+ slope-only TwoBoneIK.Solve) + skinning pass for this update.
        var result = ActionSliceRig.EvaluatePoseWithFootIk(
            skeleton, localPose.AsSpan(0, n), boneModelWorlds.AsSpan(0, n), skinMatrices.AsSpan(0, n),
            ikEnabled, leftFootTarget, rightFootTarget, ActionSliceRig.KneePoleModelSpace, 1f);
        IkApplied = result.IkApplied;
        float err = 0f;
        if (result.LeftSolved && float.IsFinite(result.LeftError)) err = MathF.Max(err, result.LeftError);
        if (result.RightSolved && float.IsFinite(result.RightError)) err = MathF.Max(err, result.RightError);
        IkMaxError = err;
    }

    /// <summary>Holds the current pose (paused / telemetry-only frames) without advancing time.</summary>
    public void HoldPose() { }

    public ReadOnlySpan<Matrix4x4> SkinMatrices => skinMatrices.AsSpan(0, JointCount);
    public ReadOnlySpan<Matrix4x4> BoneModelWorlds => boneModelWorlds.AsSpan(0, JointCount);

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        runtime.Dispose();
    }
}
