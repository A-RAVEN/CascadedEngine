using System;
using System.Collections.Generic;
using System.Numerics;
using Scripting.Managed.Assets;

namespace Cascaded.Animation;

/// <summary>内部行向量四元数/向量安全数学工具（与 SkeletonPoseEvaluator 行向量矩阵约定对齐）。</summary>
internal static class AnimMath
{
    /// <summary>
    /// 行向量矩阵乘积约定下的四元数乘法：结果的旋转矩阵 == M(a) * M(b)。
    /// System.Numerics 的 <see cref="Quaternion.Concatenate"/> 语义为「先 a 后 b」（行向量），
    /// 等价于矩阵 M(a) * M(b)（已由单测逐元素对拍）。
    /// </summary>
    internal static Quaternion RowMul(Quaternion a, Quaternion b) => Quaternion.Concatenate(a, b);

    internal static Quaternion NormalizeSafe(Quaternion q)
    {
        float lenSq = q.LengthSquared();
        if (!float.IsFinite(lenSq) || lenSq < 1e-12f) return Quaternion.Identity;
        return Quaternion.Normalize(q);
    }

    internal static Vector3 NormalizeSafe(Vector3 v, Vector3 fallback)
    {
        float lenSq = v.LengthSquared();
        if (!float.IsFinite(lenSq) || lenSq < 1e-16f) return fallback;
        return v / MathF.Sqrt(lenSq);
    }

    /// <summary>行向量最短半球旋转差值：返回 q 使 M(q) * M(reference) == M(target)（按最短弧）。</summary>
    internal static Quaternion DeltaRow(Quaternion target, Quaternion reference)
    {
        Quaternion t = NormalizeSafe(target);
        Quaternion r = NormalizeSafe(reference);
        Quaternion inv = Quaternion.Inverse(r);
        return NormalizeSafe(RowMul(t, inv));
    }

    /// <summary>把单位四元数转为轴角向量（最短弧，角度 [0, π]）；q 与 -q 视作同一旋转。</summary>
    internal static Vector3 ToRotationVector(Quaternion q)
    {
        q = NormalizeSafe(q);
        if (q.W < 0f)
            q = new Quaternion(-q.X, -q.Y, -q.Z, -q.W);
        float sinHalf = MathF.Sqrt(MathF.Max(0f, q.X * q.X + q.Y * q.Y + q.Z * q.Z));
        if (sinHalf < 1e-7f) return Vector3.Zero;
        float angle = 2f * MathF.Atan2(sinHalf, Math.Clamp(q.W, -1f, 1f));
        return new Vector3(q.X, q.Y, q.Z) * (angle / sinHalf);
    }

    /// <summary>轴角向量转单位四元数（角度 &gt; π 时按最短弧归约）。</summary>
    internal static Quaternion FromRotationVector(Vector3 rotVector)
    {
        if (!float.IsFinite(rotVector.X) || !float.IsFinite(rotVector.Y) || !float.IsFinite(rotVector.Z))
            return Quaternion.Identity;
        float angle = rotVector.Length();
        if (angle < 1e-7f) return Quaternion.Identity;
        Vector3 axis = rotVector / angle;
        return Quaternion.CreateFromAxisAngle(axis, angle);
    }

    internal static float SafeFloat(float value, float fallback = 1f) =>
        float.IsFinite(value) ? value : fallback;

    internal static float SafeComponent(float value, float fallback = 1f) =>
        float.IsFinite(value) && MathF.Abs(value) > 1e-6f ? value : fallback;
}

/// <summary>
/// 分层骨骼遮罩（ANIM-03 D2/D3）：支持按骨骼名白名单或 <see cref="IncludeSubtree"/> 构造，
/// 首次绑定 Skeleton 时按拓扑序展平为与 JointCount 等长的 float 权重表（0..1 钳位，O(1) 数组访问）。
/// </summary>
public sealed class AvatarMask
{
    private readonly List<string> m_whitelist = new();
    private readonly List<string> m_subtreeRoots = new();
    private float[] m_compiled;
    private Skeleton m_compiledFor;

    public AvatarMask Include(params string[] boneNames)
    {
        if (boneNames != null)
        {
            for (int i = 0; i < boneNames.Length; ++i)
            {
                string name = boneNames[i];
                if (!string.IsNullOrEmpty(name) && !m_whitelist.Contains(name))
                    m_whitelist.Add(name);
            }
        }
        Invalidate();
        return this;
    }

    public AvatarMask IncludeSubtree(Skeleton skeleton, string rootBoneName)
    {
        if (!string.IsNullOrEmpty(rootBoneName) && !m_subtreeRoots.Contains(rootBoneName))
            m_subtreeRoots.Add(rootBoneName);
        Invalidate();
        return this;
    }

    public AvatarMask Invalidate()
    {
        m_compiled = null;
        m_compiledFor = null;
        return this;
    }

    /// <summary>展平为与 skeleton.JointCount 等长的权重表（0..1 钳位）；同一 Skeleton 复用缓存数组。</summary>
    public float[] Compile(Skeleton skeleton)
    {
        ArgumentNullException.ThrowIfNull(skeleton);
        if (m_compiled != null && ReferenceEquals(m_compiledFor, skeleton))
            return m_compiled;

        int n = skeleton.JointCount;
        var weights = new float[n];
        for (int i = 0; i < m_whitelist.Count; ++i)
        {
            int idx = skeleton.FindJointIndex(m_whitelist[i]);
            if (idx >= 0 && idx < n) weights[idx] = 1f;
        }
        if (m_subtreeRoots.Count > 0)
        {
            var inSubtree = new bool[n];
            var parents = skeleton.ParentIndices;
            for (int r = 0; r < m_subtreeRoots.Count; ++r)
            {
                int rootIdx = skeleton.FindJointIndex(m_subtreeRoots[r]);
                if (rootIdx < 0 || rootIdx >= n) continue;
                Array.Clear(inSubtree, 0, n);
                for (int i = 0; i < n; ++i)
                {
                    if (i == rootIdx)
                        inSubtree[i] = true;
                    else if (parents != null && i < parents.Length)
                    {
                        int p = parents[i];
                        if (p >= 0 && p < i && inSubtree[p]) inSubtree[i] = true;
                    }
                    if (inSubtree[i]) weights[i] = 1f;
                }
            }
        }
        for (int i = 0; i < n; ++i)
            weights[i] = Math.Clamp(weights[i], 0f, 1f);
        m_compiled = weights;
        m_compiledFor = skeleton;
        return weights;
    }
}

/// <summary>
/// 姿态管道混合算子（ANIM-03 D3）：
/// - <see cref="BlendPerBone"/>：Override 局部覆盖（如上半身挥剑），w == 0 快速透传零无谓 Slerp；
/// - <see cref="ApplyAdditive"/>：相对参考姿态的差值叠加（如呼吸/受击抖动/瞄准偏移），
///   公式按行向量约定与 SkeletonPoseEvaluator / SceneTransformMath 对齐。
/// </summary>
public static class PoseOps
{
    public static void BlendPerBone(
        ReadOnlySpan<JointLocalPose> basePose,
        ReadOnlySpan<JointLocalPose> overridePose,
        ReadOnlySpan<float> weights,
        float layerWeight,
        Span<JointLocalPose> dstPose)
    {
        int n = Math.Min(Math.Min(basePose.Length, overridePose.Length), dstPose.Length);
        int wCount = Math.Min(n, weights.Length);
        float layer = float.IsFinite(layerWeight) ? Math.Clamp(layerWeight, 0f, 1f) : 0f;
        if (layer <= 0f)
        {
            for (int i = 0; i < n; ++i) dstPose[i] = basePose[i];
            return;
        }
        for (int i = 0; i < n; ++i)
        {
            float w = i < wCount ? Math.Clamp(weights[i] * layer, 0f, 1f) : 0f;
            if (w <= 0f)
            {
                dstPose[i] = basePose[i];
                continue;
            }
            if (w >= 1f)
            {
                dstPose[i] = overridePose[i];
                continue;
            }
            JointLocalPose b = basePose[i];
            JointLocalPose o = overridePose[i];
            dstPose[i] = new JointLocalPose(
                Vector3.Lerp(b.Translation, o.Translation, w),
                AnimationSampler.ShortestArcSlerp(b.Rotation, o.Rotation, w),
                Vector3.Lerp(b.Scale, o.Scale, w));
        }
    }

    public static void ApplyAdditive(
        ReadOnlySpan<JointLocalPose> basePose,
        ReadOnlySpan<JointLocalPose> additivePose,
        ReadOnlySpan<JointLocalPose> refPose,
        float weight,
        Span<JointLocalPose> dstPose)
    {
        int n = Math.Min(Math.Min(basePose.Length, additivePose.Length), Math.Min(refPose.Length, dstPose.Length));
        float w = float.IsFinite(weight) ? weight : 0f;
        if (w == 0f)
        {
            for (int i = 0; i < n; ++i) dstPose[i] = basePose[i];
            return;
        }
        for (int i = 0; i < n; ++i)
        {
            JointLocalPose b = basePose[i];
            JointLocalPose a = additivePose[i];
            JointLocalPose r = refPose[i];

            Vector3 translation = b.Translation + (a.Translation - r.Translation) * w;

            Quaternion delta = AnimMath.DeltaRow(a.Rotation, r.Rotation); // add.R * Inverse(ref.R)（行向量）
            Quaternion weightedDelta = AnimationSampler.ShortestArcSlerp(Quaternion.Identity, delta, w);
            Quaternion rotation = AnimMath.NormalizeSafe(AnimMath.RowMul(weightedDelta, AnimMath.NormalizeSafe(b.Rotation)));

            Vector3 ratio = new(
                AnimMath.SafeFloat(a.Scale.X) / AnimMath.SafeComponent(r.Scale.X),
                AnimMath.SafeFloat(a.Scale.Y) / AnimMath.SafeComponent(r.Scale.Y),
                AnimMath.SafeFloat(a.Scale.Z) / AnimMath.SafeComponent(r.Scale.Z));
            Vector3 scale = b.Scale * Vector3.Lerp(Vector3.One, ratio, w);

            dstPose[i] = new JointLocalPose(translation, rotation, scale);
        }
    }
}
