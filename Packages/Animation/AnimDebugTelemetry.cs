using System;
using System.Numerics;
using Scripting.Managed;
using Scripting.Managed.Assets;

namespace Cascaded.Animation;

/// <summary>
/// 代码优先动画管道运行时（ANIM-03 D7 / US4）：组合声明式状态机、BlendSpace1D、MontageSlot、
/// Inertializer 与 Component-Space 蒙皮矩阵，并以按需拉取提供者注册到零耦合的
/// <see cref="AnimDebugRegistry"/>。
/// - 关闭监视器且未调用 CLI anim.inspect 时永不构建 <see cref="AnimDebugSnapshot"/>（热路径 0 快照开销）；
/// - 热路径 Update 稳态 0 B GC 分配（预分配姿态/矩阵缓冲、预分配 Montage 剪辑缓冲与通知槽）；
/// - 释放时确定性补发所有活跃 NotifyState.End() 并注销遥测提供者。
/// </summary>
public sealed class AnimPipelineRuntime<TState> : IDisposable where TState : struct, Enum
{
    private readonly PoseBuffer m_scratch;
    private readonly JointLocalPose[] m_basePose;
    private readonly JointLocalPose[] m_preInertialPose;
    private readonly JointLocalPose[] m_localPose;
    private readonly Matrix4x4[] m_boneModelWorlds;
    private readonly Matrix4x4[] m_skinMatrices;
    private readonly AnimationSamplingCursors m_stateCursors = new();
    private readonly Func<AnimDebugSnapshot> m_snapshotProvider;

    private float m_elapsed;
    private float m_blendSpaceClock;
    private bool m_disposed;

    public string EntityId { get; }
    public Skeleton Skeleton { get; }
    public AnimStateMachineDefinition<TState> Definition { get; }
    public AnimStateMachineInstance<TState> StateMachine { get; }
    public MontageSlot Montage { get; }
    public Inertializer Inertializer { get; }
    public NotifyStateTracker NotifyStates => Montage.NotifyStates;

    /// <summary>可选：设置后底座姿态改为按标量参数混合该 1D 混合空间（保留 Montage/Inertializer 叠加）。</summary>
    public BlendSpace1D BlendSpace { get; set; }
    public float BlendSpaceParameter { get; set; }
    public float BlendSpaceLoopDuration { get; set; } = 1f;

    public float ElapsedTime => m_elapsed;

    public ReadOnlySpan<JointLocalPose> BasePose => m_basePose.AsSpan(0, Skeleton.JointCount);
    public ReadOnlySpan<JointLocalPose> LocalPose => m_localPose.AsSpan(0, Skeleton.JointCount);
    public ReadOnlySpan<Matrix4x4> BoneModelWorlds => m_boneModelWorlds.AsSpan(0, Skeleton.JointCount);
    public ReadOnlySpan<Matrix4x4> SkinMatrices => m_skinMatrices.AsSpan(0, Skeleton.JointCount);

    public AnimPipelineRuntime(string entityId, Skeleton skeleton, AnimStateMachineDefinition<TState> definition)
    {
        if (string.IsNullOrEmpty(entityId)) throw new ArgumentException("entityId 不能为空", nameof(entityId));
        Skeleton = skeleton ?? throw new ArgumentNullException(nameof(skeleton));
        Definition = definition ?? throw new ArgumentNullException(nameof(definition));
        EntityId = entityId;

        int n = skeleton.JointCount;
        m_basePose = new JointLocalPose[n];
        m_preInertialPose = new JointLocalPose[n];
        m_localPose = new JointLocalPose[n];
        m_boneModelWorlds = new Matrix4x4[n];
        m_skinMatrices = new Matrix4x4[n];
        m_scratch = new PoseBuffer(n * 2);

        StateMachine = new AnimStateMachineInstance<TState>(definition);
        Montage = new MontageSlot("DefaultSlot", skeleton);
        Inertializer = new Inertializer();
        Inertializer.EnsureCapacity(n);

        AnimationSampler.FillBindPose(skeleton, m_basePose);
        Array.Copy(m_basePose, m_preInertialPose, n);
        Array.Copy(m_basePose, m_localPose, n);
        SkeletonPoseEvaluator.EvaluateComponentSpace(skeleton, m_localPose.AsSpan(0, n), m_boneModelWorlds.AsSpan(0, n));
        SkeletonPoseEvaluator.ComputeSkinMatricesFromComponentSpace(skeleton, m_boneModelWorlds.AsSpan(0, n), m_skinMatrices.AsSpan(0, n));

        m_snapshotProvider = BuildSnapshot;
        AnimDebugRegistry.RegisterProvider(EntityId, m_snapshotProvider);
    }

    public bool PlayMontage(AnimMontage montage, string startSection = null, float rate = 1f) =>
        Montage.Play(montage, startSection, rate);

    public bool PlayMontage(AnimMontage montage, AnimationClip clip, string startSection = null, float rate = 1f) =>
        Montage.Play(montage, clip, startSection, rate);

    /// <summary>
    /// 推进一帧：状态机评估 → 底座姿态（BlendSpace1D 或状态剪辑）→ Montage 槽混合 →
    /// Inertializer 五次多项式惯性衰减 → 单趟 FK + 单趟蒙皮矩阵。稳态零 GC 分配。
    /// </summary>
    public void Update(float deltaSeconds)
    {
        if (m_disposed) return;
        if (!(deltaSeconds > 0f) || !float.IsFinite(deltaSeconds)) deltaSeconds = 0f;
        m_elapsed += deltaSeconds;

        StateMachine.Update(deltaSeconds);

        int n = Skeleton.JointCount;
        Span<JointLocalPose> basePose = m_basePose.AsSpan(0, n);
        if (BlendSpace != null)
        {
            m_blendSpaceClock += deltaSeconds;
            float loop = BlendSpaceLoopDuration > 1e-4f && float.IsFinite(BlendSpaceLoopDuration) ? BlendSpaceLoopDuration : 1f;
            float normalized = m_blendSpaceClock / loop;
            normalized -= MathF.Floor(normalized);
            BlendSpace.Evaluate(Skeleton, BlendSpaceParameter, normalized, basePose, m_scratch);
        }
        else
        {
            AnimationClip clip = Definition.GetStateClip(StateMachine.CurrentState);
            if (clip != null)
            {
                float duration = clip.Duration;
                float time = duration > 0f ? StateMachine.StateTime % duration : StateMachine.StateTime;
                AnimationSampler.SampleClip(clip, Skeleton, time, basePose, m_stateCursors);
            }
            else
            {
                AnimationSampler.FillBindPose(Skeleton, basePose);
            }
        }

        Montage.Advance(deltaSeconds);
        Span<JointLocalPose> preInertial = m_preInertialPose.AsSpan(0, n);
        Montage.Evaluate(basePose, preInertial);
        Inertializer.Update(preInertial, deltaSeconds, m_localPose.AsSpan(0, n));

        SkeletonPoseEvaluator.EvaluateComponentSpace(Skeleton, m_localPose.AsSpan(0, n), m_boneModelWorlds.AsSpan(0, n));
        SkeletonPoseEvaluator.ComputeSkinMatricesFromComponentSpace(Skeleton, m_boneModelWorlds.AsSpan(0, n), m_skinMatrices.AsSpan(0, n));
    }

    /// <summary>按需构建只读遥测快照（仅 CLI anim.inspect / 打开监视器时调用）。</summary>
    public AnimDebugSnapshot BuildSnapshot()
    {
        var snapshot = new AnimDebugSnapshot
        {
            EntityId = EntityId,
        };
        StateMachine.AppendDebugSnapshot(snapshot);

        snapshot.MontageSlots.Add(new AnimDebugMontageSlot
        {
            Slot = Montage.SlotName,
            Montage = Montage.CurrentMontage?.Name ?? string.Empty,
            Section = Montage.CurrentSectionName,
            Active = Montage.IsPlaying,
            BlendingOut = Montage.IsStopping,
            Weight = Montage.Weight,
            Time = Montage.CurrentTime,
            Duration = Montage.SectionDuration,
            Progress = Montage.Progress,
            BlendOutRemaining = Montage.BlendOutRemaining,
            ActiveNotifyStates = Montage.ActiveNotifyStateCount,
        });

        snapshot.Layers.Add(new AnimDebugLayer { Name = "Base", Weight = 1f });
        snapshot.Layers.Add(new AnimDebugLayer { Name = Montage.SlotName, Weight = Montage.Weight });

        snapshot.Inertializer = new AnimDebugInertializer
        {
            Active = Inertializer.IsActive,
            Duration = Inertializer.Duration,
            Remaining = Inertializer.Remaining,
            Progress = Inertializer.Progress,
        };

        if (BlendSpace != null)
        {
            snapshot.Layers.Add(new AnimDebugLayer { Name = "BlendSpace1D", Weight = 1f });
        }
        return snapshot;
    }

    public void Dispose()
    {
        if (m_disposed) return;
        m_disposed = true;
        AnimDebugRegistry.UnregisterProvider(EntityId, m_snapshotProvider);
        Montage.Dispose();
    }
}
