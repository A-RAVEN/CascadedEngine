using System;
using System.Collections.Generic;
using System.Numerics;
using System.Threading;
using System.Threading.Tasks;
using Scripting.Managed;
using Scripting.Managed.Assets;

namespace Cascaded.Animation;

/// <summary>
/// 单角色骨骼动画运行时播放实例（ANIM-02 D3/D4）：
/// 持有可复用的姿态/矩阵/游标缓冲，支持双剪辑 Crossfade、跨循环边界精确事件派发、
/// 非破坏性 Scrub 预览与 O(1) 骨骼挂点矩阵查询。
/// </summary>
public sealed class AnimatorInstance
{
    public string EntityId { get; }
    public Skeleton Skeleton { get; private set; }
    public AnimationClip CurrentClip { get; private set; }
    public AnimationClip PreviousClip { get; private set; }
    public float CurrentTime { get; private set; }
    public float PreviousTime { get; private set; }
    public float Speed { get; set; } = 1.0f;
    public bool Loop { get; set; } = true;
    public bool PreviousLoop { get; private set; } = true;
    public bool Playing { get; set; } = true;
    public float CrossfadeDuration { get; private set; }
    public float CrossfadeElapsed { get; private set; }
    public bool IsCrossfading => PreviousClip != null && CrossfadeDuration > 0f && CrossfadeElapsed < CrossfadeDuration;
    public float CrossfadeAlpha => IsCrossfading ? Math.Clamp(CrossfadeElapsed / CrossfadeDuration, 0f, 1f) : 1f;

    private readonly AnimationSamplingCursors m_currentCursors = new();
    private readonly AnimationSamplingCursors m_previousCursors = new();
    private JointLocalPose[] m_localPose = Array.Empty<JointLocalPose>();
    private JointLocalPose[] m_prevLocalPose = Array.Empty<JointLocalPose>();
    private Matrix4x4[] m_boneModelWorlds = Array.Empty<Matrix4x4>();
    private Matrix4x4[] m_skinMatrices = Array.Empty<Matrix4x4>();
    private readonly List<AnimationEvent> m_pendingEvents = new();

    public AnimatorInstance(string entityId, Skeleton skeleton)
    {
        EntityId = entityId ?? string.Empty;
        SetSkeleton(skeleton);
    }

    public ReadOnlySpan<JointLocalPose> LocalPose => m_localPose.AsSpan(0, Skeleton?.JointCount ?? 0);
    public ReadOnlySpan<Matrix4x4> BoneModelWorlds => m_boneModelWorlds.AsSpan(0, Skeleton?.JointCount ?? 0);
    public ReadOnlySpan<Matrix4x4> SkinMatrices => m_skinMatrices.AsSpan(0, Skeleton?.JointCount ?? 0);
    public IReadOnlyList<AnimationEvent> LastTriggeredEvents => m_pendingEvents;

    public void SetSkeleton(Skeleton skeleton)
    {
        Skeleton = skeleton ?? throw new ArgumentNullException(nameof(skeleton));
        int n = skeleton.JointCount;
        if (m_localPose.Length < n)
        {
            m_localPose = new JointLocalPose[n];
            m_prevLocalPose = new JointLocalPose[n];
            m_boneModelWorlds = new Matrix4x4[n];
            m_skinMatrices = new Matrix4x4[n];
        }
        AnimationSampler.FillBindPose(skeleton, m_localPose.AsSpan(0, n));
        SkeletonPoseEvaluator.EvaluateBindPose(skeleton, m_boneModelWorlds.AsSpan(0, n), m_skinMatrices.AsSpan(0, n));
    }

    public void Play(AnimationClip clip, float crossfadeSeconds = 0f, bool loop = true)
    {
        if (crossfadeSeconds > 0f && CurrentClip != null && clip != null)
        {
            PreviousClip = CurrentClip;
            PreviousTime = CurrentTime;
            PreviousLoop = Loop;
            CrossfadeDuration = crossfadeSeconds;
            CrossfadeElapsed = 0f;
            m_previousCursors.Reset();
        }
        else
        {
            PreviousClip = null;
            CrossfadeDuration = 0f;
            CrossfadeElapsed = 0f;
        }

        CurrentClip = clip;
        CurrentTime = 0f;
        Loop = loop;
        Playing = true;
        m_currentCursors.Reset();
    }

    /// <summary>非破坏性预览拖动：定位时间并立即求值姿态，不触发游戏玩法事件。</summary>
    public void Scrub(float time)
    {
        m_pendingEvents.Clear();
        PreviousClip = null;
        CrossfadeDuration = 0f;
        CrossfadeElapsed = 0f;
        if (float.IsNaN(time)) time = 0f;
        if (CurrentClip != null && CurrentClip.Duration > 0f)
            CurrentTime = Math.Clamp(time, 0f, CurrentClip.Duration);
        else
            CurrentTime = float.IsPositiveInfinity(time) ? 0f : MathF.Max(0f, time);
        EvaluatePoseOnly();
    }

    public void AdvanceTimeOnly(float deltaSeconds)
    {
        m_pendingEvents.Clear();
        if (!Playing || CurrentClip == null || !float.IsFinite(deltaSeconds) || deltaSeconds <= 0f)
            return;

        float dt = deltaSeconds * Speed;
        if (!float.IsFinite(dt) || dt <= 0f) return;

        float prevTime = CurrentTime;
        float duration = CurrentClip.Duration;
        if (duration <= 0f)
        {
            CurrentTime = 0f;
        }
        else if (Loop)
        {
            float rawNext = prevTime + dt;
            int wraps = (int)MathF.Floor(rawNext / duration);
            float nextTime = rawNext - wraps * duration;
            if (nextTime < 0f) nextTime = 0f;
            CollectLoopEvents(CurrentClip, prevTime, nextTime, wraps, m_pendingEvents);
            CurrentTime = nextTime;
        }
        else
        {
            float nextTime = MathF.Min(prevTime + dt, duration);
            CollectLinearEvents(CurrentClip, prevTime, nextTime, duration, m_pendingEvents);
            CurrentTime = nextTime;
        }

        if (PreviousClip != null)
        {
            CrossfadeElapsed += deltaSeconds;
            if (CrossfadeElapsed >= CrossfadeDuration)
            {
                PreviousClip = null;
                CrossfadeDuration = 0f;
                CrossfadeElapsed = 0f;
            }
            else if (PreviousClip.Duration > 0f)
            {
                float pNext = PreviousTime + dt;
                PreviousTime = PreviousLoop ? (pNext % PreviousClip.Duration) : MathF.Min(pNext, PreviousClip.Duration);
            }
        }
    }

    /// <summary>纯线程安全姿态与蒙皮矩阵求值（可由 ScriptTaskScope.ParallelFor 在工作线程并发调用）。</summary>
    public void EvaluatePoseOnly()
    {
        int n = Skeleton.JointCount;
        if (n == 0) return;

        Span<JointLocalPose> dstLocal = m_localPose.AsSpan(0, n);
        if (CurrentClip == null)
        {
            AnimationSampler.FillBindPose(Skeleton, dstLocal);
        }
        else if (IsCrossfading)
        {
            Span<JointLocalPose> prevLocal = m_prevLocalPose.AsSpan(0, n);
            AnimationSampler.SampleClip(PreviousClip, Skeleton, PreviousTime, prevLocal, m_previousCursors);
            AnimationSampler.SampleClip(CurrentClip, Skeleton, CurrentTime, dstLocal, m_currentCursors);
            AnimationSampler.BlendPoses(prevLocal, dstLocal, CrossfadeAlpha, dstLocal);
        }
        else
        {
            AnimationSampler.SampleClip(CurrentClip, Skeleton, CurrentTime, dstLocal, m_currentCursors);
        }

        SkeletonPoseEvaluator.EvaluateForwardKinematics(
            Skeleton, dstLocal, m_boneModelWorlds.AsSpan(0, n), m_skinMatrices.AsSpan(0, n));
    }

    public void Update(float deltaSeconds, Action<AnimationEvent> onEvent = null)
    {
        AdvanceTimeOnly(deltaSeconds);
        EvaluatePoseOnly();
        if (onEvent != null && m_pendingEvents.Count > 0)
        {
            for (int i = 0; i < m_pendingEvents.Count; ++i)
                onEvent(m_pendingEvents[i]);
        }
    }

    public bool TryGetBoneWorldMatrix(string jointName, Matrix4x4 entityWorldMatrix, out Matrix4x4 boneWorldMatrix) =>
        SkeletonPoseEvaluator.TryGetBoneWorldMatrix(
            Skeleton, BoneModelWorlds, entityWorldMatrix, jointName, out boneWorldMatrix);

    private static void SortSlice(List<AnimationEvent> list, int startIndex)
    {
        // In-place insertion sort: stable, O(k) for already-ordered events, and strictly 0 B GC allocation.
        for (int i = startIndex + 1; i < list.Count; ++i)
        {
            AnimationEvent key = list[i];
            int j = i - 1;
            while (j >= startIndex && list[j].Time > key.Time)
            {
                list[j + 1] = list[j];
                --j;
            }
            list[j + 1] = key;
        }
    }

    private static void CollectLinearEvents(AnimationClip clip, float prevTime, float nextTime, float duration, List<AnimationEvent> output)
    {
        var events = clip.Events;
        if (events == null || events.Length == 0 || nextTime <= prevTime) return;
        int start = output.Count;
        bool reachedEnd = nextTime >= duration;
        for (int i = 0; i < events.Length; ++i)
        {
            float t = events[i].Time;
            bool hit = (t >= prevTime && t < nextTime) || (reachedEnd && MathF.Abs(t - duration) <= 1e-6f && prevTime < duration);
            if (hit) output.Add(events[i]);
        }
        SortSlice(output, start);
    }

    private static void CollectLoopEvents(AnimationClip clip, float prevTime, float wrappedNext, int wraps, List<AnimationEvent> output)
    {
        var events = clip.Events;
        if (events == null || events.Length == 0) return;
        float duration = clip.Duration;
        if (wraps <= 0)
        {
            int start = output.Count;
            for (int i = 0; i < events.Length; ++i)
                if (events[i].Time >= prevTime && events[i].Time < wrappedNext)
                    output.Add(events[i]);
            SortSlice(output, start);
            return;
        }

        // Segment 1: [prevTime, duration] (include exact t == duration boundary when advancing across loop end)
        int seg1Start = output.Count;
        for (int i = 0; i < events.Length; ++i)
        {
            float t = events[i].Time;
            bool hit = (t >= prevTime && t < duration) || (MathF.Abs(t - duration) <= 1e-6f && prevTime < duration);
            if (hit) output.Add(events[i]);
        }
        SortSlice(output, seg1Start);

        // Full intermediate loops if dt spanned > 1 loop (in-place sort, zero extra List alloc)
        if (wraps > 1)
        {
            int fullStart = output.Count;
            for (int i = 0; i < events.Length; ++i)
                if (events[i].Time >= 0f && events[i].Time <= duration + 1e-6f)
                    output.Add(events[i]);
            SortSlice(output, fullStart);
            int fullCount = output.Count - fullStart;
            for (int w = 2; w < wraps; ++w)
                for (int k = 0; k < fullCount; ++k)
                    output.Add(output[fullStart + k]);
        }

        // Segment 2: [0, wrappedNext)
        int seg2Start = output.Count;
        for (int i = 0; i < events.Length; ++i)
            if (events[i].Time >= 0f && events[i].Time < wrappedNext)
                output.Add(events[i]);
        SortSlice(output, seg2Start);
    }
}

/// <summary>
/// 无递归拓扑序前向运动学（FK）与 CPU 参考蒙皮真值求值器（ANIM-02 D2/D4）：
/// 严格与 Scripting/Managed/Scene/SceneTransformMath.cs 行向量约定对齐：
///   localM    = S * R * T
///   worldM[j] = parent &lt; 0 ? localM : localM * worldM[parent]
///   skinM[j]  = invBind[j] * worldM[j]
/// GPU 上传时执行单次 Matrix4x4.Transpose(skinM[j])，与 SkinnedLit.slang 的 mul(skinM, float4(pos, 1.0)) 数学等价。
/// </summary>
public static class SkeletonPoseEvaluator
{
    public static Matrix4x4 ComposeLocalMatrix(in JointLocalPose pose) =>
        Matrix4x4.CreateScale(pose.Scale) *
        Matrix4x4.CreateFromQuaternion(pose.Rotation) *
        Matrix4x4.CreateTranslation(pose.Translation);

    public static void EvaluateBindPose(Skeleton skeleton, Span<Matrix4x4> boneModelWorlds, Span<Matrix4x4> skinMatrices)
    {
        int n = skeleton.JointCount;
        var parents = skeleton.ParentIndices;
        var t = skeleton.BindLocalTranslations;
        var r = skeleton.BindLocalRotations;
        var s = skeleton.BindLocalScales;
        var ibms = skeleton.InverseBindMatrices;

        for (int j = 0; j < n; ++j)
        {
            Matrix4x4 localM = Matrix4x4.CreateScale(s[j]) * Matrix4x4.CreateFromQuaternion(r[j]) * Matrix4x4.CreateTranslation(t[j]);
            int p = parents[j];
            Matrix4x4 worldM = p < 0 ? localM : (localM * boneModelWorlds[p]);
            boneModelWorlds[j] = worldM;
            skinMatrices[j] = ibms[j] * worldM;
        }
    }

    /// <summary>
    /// 单趟拓扑序 FK 进入模型空间（ANIM-03 D6）：只计算 boneModelWorlds（无重复 skin 矩阵乘法）。
    /// 与 <see cref="ComputeSkinMatricesFromComponentSpace"/> 组合支持 Component-Space IK 后处理零冗余 FK。
    /// </summary>
    public static void EvaluateComponentSpace(
        Skeleton skeleton,
        ReadOnlySpan<JointLocalPose> localPoses,
        Span<Matrix4x4> boneModelWorlds)
    {
        int n = skeleton.JointCount;
        var parents = skeleton.ParentIndices;
        for (int j = 0; j < n; ++j)
        {
            Matrix4x4 localM = ComposeLocalMatrix(localPoses[j]);
            int p = parents[j];
            boneModelWorlds[j] = p < 0 ? localM : (localM * boneModelWorlds[p]);
        }
    }

    /// <summary>单趟由模型空间骨骼矩阵生成蒙皮矩阵：skinM[j] = invBind[j] * worldM[j]（ANIM-03 D6）。</summary>
    public static void ComputeSkinMatricesFromComponentSpace(
        Skeleton skeleton,
        ReadOnlySpan<Matrix4x4> boneModelWorlds,
        Span<Matrix4x4> skinMatrices)
    {
        int n = skeleton.JointCount;
        var ibms = skeleton.InverseBindMatrices;
        for (int j = 0; j < n; ++j)
            skinMatrices[j] = ibms[j] * boneModelWorlds[j];
    }

    public static void EvaluateForwardKinematics(
        Skeleton skeleton,
        ReadOnlySpan<JointLocalPose> localPoses,
        Span<Matrix4x4> boneModelWorlds,
        Span<Matrix4x4> skinMatrices)
    {
        EvaluateComponentSpace(skeleton, localPoses, boneModelWorlds);
        ComputeSkinMatricesFromComponentSpace(skeleton, boneModelWorlds, skinMatrices);
    }

    /// <summary>将行向量 skinMatrices 经单次 Transpose 打包为 GPU 列向量乘（mul(skinM, pos)）布局。</summary>
    public static void PackForGpuUpload(ReadOnlySpan<Matrix4x4> cpuSkinMatrices, Span<Matrix4x4> gpuDst)
    {
        int n = Math.Min(cpuSkinMatrices.Length, gpuDst.Length);
        for (int i = 0; i < n; ++i)
            gpuDst[i] = Matrix4x4.Transpose(cpuSkinMatrices[i]);
    }

    /// <summary>获取骨骼在场景世界空间中的矩阵：worldM[jointIndex] * entityWorldMatrix。</summary>
    public static bool TryGetBoneWorldMatrix(
        Skeleton skeleton,
        ReadOnlySpan<Matrix4x4> boneModelWorlds,
        Matrix4x4 entityWorldMatrix,
        string jointName,
        out Matrix4x4 boneWorldMatrix)
    {
        boneWorldMatrix = Matrix4x4.Identity;
        if (skeleton == null || string.IsNullOrEmpty(jointName)) return false;
        int idx = skeleton.FindJointIndex(jointName);
        if (idx < 0 || idx >= boneModelWorlds.Length) return false;
        boneWorldMatrix = boneModelWorlds[idx] * entityWorldMatrix;
        return true;
    }

    /// <summary>CPU 参考 4 骨骼线性混合蒙皮真值（用于对照验证 Vulkan/D3D12 GPU 蒙皮渲染像素）。</summary>
    public static Vector3 ComputeCpuReferenceSkinnedPosition(
        Vector3 localPosition,
        ushort j0, ushort j1, ushort j2, ushort j3,
        Vector4 weights,
        ReadOnlySpan<Matrix4x4> cpuSkinMatrices)
    {
        float wSum = weights.X + weights.Y + weights.Z + weights.W;
        if (wSum <= 1e-5f || cpuSkinMatrices.Length == 0)
            return localPosition;

        Vector3 result = Vector3.Zero;
        if (weights.X > 0f) result += weights.X * Vector3.Transform(localPosition, cpuSkinMatrices[j0]);
        if (weights.Y > 0f) result += weights.Y * Vector3.Transform(localPosition, cpuSkinMatrices[j1]);
        if (weights.Z > 0f) result += weights.Z * Vector3.Transform(localPosition, cpuSkinMatrices[j2]);
        if (weights.W > 0f) result += weights.W * Vector3.Transform(localPosition, cpuSkinMatrices[j3]);
        return result;
    }

    public static Vector3 ComputeCpuReferenceSkinnedNormal(
        Vector3 localNormal,
        ushort j0, ushort j1, ushort j2, ushort j3,
        Vector4 weights,
        ReadOnlySpan<Matrix4x4> cpuSkinMatrices)
    {
        float wSum = weights.X + weights.Y + weights.Z + weights.W;
        if (wSum <= 1e-5f || cpuSkinMatrices.Length == 0)
            return Vector3.Normalize(localNormal);

        Vector3 result = Vector3.Zero;
        if (weights.X > 0f) result += weights.X * Vector3.TransformNormal(localNormal, cpuSkinMatrices[j0]);
        if (weights.Y > 0f) result += weights.Y * Vector3.TransformNormal(localNormal, cpuSkinMatrices[j1]);
        if (weights.Z > 0f) result += weights.Z * Vector3.TransformNormal(localNormal, cpuSkinMatrices[j2]);
        if (weights.W > 0f) result += weights.W * Vector3.TransformNormal(localNormal, cpuSkinMatrices[j3]);
        float lenSq = result.LengthSquared();
        return lenSq > 1e-8f ? Vector3.Normalize(result) : Vector3.UnitY;
    }
}

/// <summary>
/// 多角色骨骼动画批求值系统（ANIM-02 D4）：
/// 活跃角色 &lt;= 1 时直接主线程求值，&gt;= 2 时经 ScriptTaskScope.ParallelFor 并行分块求值，
/// 各角色写入不重叠切片，零锁竞争、与串行逐比特一致。
/// </summary>
public sealed class AnimationSystem
{
    public void UpdateAll(
        IReadOnlyList<AnimatorInstance> animators,
        float deltaSeconds,
        ScriptTaskScope tasks = null,
        Action<AnimatorInstance, AnimationEvent> onEvent = null,
        bool forceSerial = false)
    {
        if (animators == null || animators.Count == 0) return;
        int count = animators.Count;

        if (forceSerial || count <= 1)
        {
            for (int i = 0; i < count; ++i)
            {
                var inst = animators[i];
                if (inst == null) continue;
                inst.AdvanceTimeOnly(deltaSeconds);
                inst.EvaluatePoseOnly();
            }
        }
        else if (tasks != null)
        {
            tasks.ParallelFor(count, (start, end, ct) =>
            {
                for (int i = start; i < end; ++i)
                {
                    ct.ThrowIfCancellationRequested();
                    var inst = animators[i];
                    if (inst == null) continue;
                    inst.AdvanceTimeOnly(deltaSeconds);
                    inst.EvaluatePoseOnly();
                }
            });
        }
        else
        {
            Parallel.For(0, count, i =>
            {
                var inst = animators[i];
                if (inst == null) return;
                inst.AdvanceTimeOnly(deltaSeconds);
                inst.EvaluatePoseOnly();
            });
        }

        // Dispatch gameplay animation events strictly in deterministic instance order on the main thread.
        if (onEvent != null)
        {
            for (int i = 0; i < count; ++i)
            {
                var inst = animators[i];
                if (inst == null || inst.LastTriggeredEvents.Count == 0) continue;
                foreach (var ev in inst.LastTriggeredEvents)
                    onEvent(inst, ev);
            }
        }
    }

    /// <summary>
    /// 在编辑态 Preview 视口中非破坏性地应用 Inspector 动画预览时间点（ANIM-02 D6）：
    /// 仅当 <paramref name="frame"/> 为 Preview 视口且匹配目标实体时，将 <paramref name="instance"/>
    /// 定位到预览剪辑与预览时间并求值姿态，不触发游戏事件，也不修改任何场景或资产数据。
    /// </summary>
    public static bool ApplyPreviewOverride(
        ViewportFrame frame,
        string entityId,
        AnimatorInstance instance,
        Func<string, AnimationClip> clipResolver = null)
    {
        if (frame == null || frame.Purpose != ViewportPurpose.Preview || instance == null || string.IsNullOrEmpty(entityId))
            return false;
        AnimationPreviewOverride ov = frame.AnimationPreview;
        if (!ov.Active || !string.Equals(ov.EntityId, entityId, StringComparison.Ordinal))
            return false;
        if (!string.IsNullOrEmpty(ov.ClipPath) && clipResolver != null)
        {
            AnimationClip clip = clipResolver(ov.ClipPath);
            if (clip != null && !ReferenceEquals(instance.CurrentClip, clip))
                instance.Play(clip, loop: true);
        }
        instance.Scrub(ov.Time);
        return true;
    }
}
