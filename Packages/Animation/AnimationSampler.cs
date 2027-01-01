using System;
using System.Numerics;
using Scripting.Managed.Assets;

namespace Cascaded.Animation;

/// <summary>单关节局部 TRS 姿态。</summary>
public struct JointLocalPose
{
    public Vector3 Translation;
    public Quaternion Rotation;
    public Vector3 Scale;

    public JointLocalPose(Vector3 translation, Quaternion rotation, Vector3 scale)
    {
        Translation = translation;
        Rotation = rotation;
        Scale = scale;
    }

    public static JointLocalPose Identity => new(Vector3.Zero, Quaternion.Identity, Vector3.One);
}

/// <summary>
/// 可复用关键帧游标缓存（ANIM-02 D3）：按轨道数按需扩容一次，稳态采样零 GC 分配。
/// </summary>
public sealed class AnimationSamplingCursors
{
    private int[] m_trans = Array.Empty<int>();
    private int[] m_rot = Array.Empty<int>();
    private int[] m_scale = Array.Empty<int>();

    internal void EnsureCapacity(int trackCount)
    {
        if (m_trans.Length < trackCount)
        {
            m_trans = new int[trackCount];
            m_rot = new int[trackCount];
            m_scale = new int[trackCount];
        }
    }

    public void Reset()
    {
        Array.Clear(m_trans);
        Array.Clear(m_rot);
        Array.Clear(m_scale);
    }

    internal ref int TranslationCursor(int trackIdx) => ref m_trans[trackIdx];
    internal ref int RotationCursor(int trackIdx) => ref m_rot[trackIdx];
    internal ref int ScaleCursor(int trackIdx) => ref m_scale[trackIdx];
}

/// <summary>
/// 确定性高精度 SoA 动画轨道采样器（ANIM-02 D3）：
/// - 统一左闭右开区间 [times[c], times[c + 1]) + 首帧/末帧钳位 + O(1) 顺序推进游标；
/// - Step：直接取左端点 c（到达或超过末帧取 last）；
/// - Linear：T/S 线性插值，R 同半球最短弧线 Slerp；
/// - CubicSpline：Khronos glTF 2.0 附录 C 标准 Hermite 三元组（仅切线项乘以区间 Δt）。
/// </summary>
public static class AnimationSampler
{
    public static void FillBindPose(Skeleton skeleton, Span<JointLocalPose> dst)
    {
        ArgumentNullException.ThrowIfNull(skeleton);
        int n = skeleton.JointCount;
        if (dst.Length < n)
            throw new ArgumentException($"输出姿态缓冲长度 {dst.Length} 小于骨骼关节数 {n}", nameof(dst));

        var t = skeleton.BindLocalTranslations;
        var r = skeleton.BindLocalRotations;
        var s = skeleton.BindLocalScales;
        for (int i = 0; i < n; ++i)
        {
            dst[i] = new JointLocalPose(t[i], r[i], s[i]);
        }
    }

    public static void SampleClip(
        AnimationClip clip,
        Skeleton skeleton,
        float time,
        Span<JointLocalPose> outLocalPoses,
        AnimationSamplingCursors cursors = null)
    {
        ArgumentNullException.ThrowIfNull(skeleton);
        FillBindPose(skeleton, outLocalPoses);
        if (clip == null || clip.Tracks == null || clip.Tracks.Length == 0)
            return;

        int jointCount = skeleton.JointCount;
        var tracks = clip.Tracks;
        cursors?.EnsureCapacity(tracks.Length);

        for (int ti = 0; ti < tracks.Length; ++ti)
        {
            var tr = tracks[ti];
            if (tr == null) continue;
            int jointIdx = tr.JointIndex;
            if (jointIdx < 0 || jointIdx >= jointCount)
                jointIdx = skeleton.FindJointIndex(tr.JointName);
            if (jointIdx < 0 || jointIdx >= jointCount)
                continue;

            ref JointLocalPose pose = ref outLocalPoses[jointIdx];
            if (tr.TranslationTimes != null && tr.TranslationTimes.Length > 0)
            {
                int c = cursors != null ? cursors.TranslationCursor(ti) : 0;
                pose.Translation = SampleVec3(tr.TranslationTimes, tr.TranslationValues, tr.TranslationInterpolation, time, ref c);
                if (cursors != null) cursors.TranslationCursor(ti) = c;
            }
            if (tr.RotationTimes != null && tr.RotationTimes.Length > 0)
            {
                int c = cursors != null ? cursors.RotationCursor(ti) : 0;
                pose.Rotation = SampleQuat(tr.RotationTimes, tr.RotationValues, tr.RotationInterpolation, time, ref c);
                if (cursors != null) cursors.RotationCursor(ti) = c;
            }
            if (tr.ScaleTimes != null && tr.ScaleTimes.Length > 0)
            {
                int c = cursors != null ? cursors.ScaleCursor(ti) : 0;
                pose.Scale = SampleVec3(tr.ScaleTimes, tr.ScaleValues, tr.ScaleInterpolation, time, ref c);
                if (cursors != null) cursors.ScaleCursor(ti) = c;
            }
        }
    }

    public static void BlendPoses(
        ReadOnlySpan<JointLocalPose> from,
        ReadOnlySpan<JointLocalPose> to,
        float alpha,
        Span<JointLocalPose> dst)
    {
        float a = Math.Clamp(alpha, 0f, 1f);
        int n = Math.Min(Math.Min(from.Length, to.Length), dst.Length);
        for (int i = 0; i < n; ++i)
        {
            dst[i] = new JointLocalPose(
                Vector3.Lerp(from[i].Translation, to[i].Translation, a),
                ShortestArcSlerp(from[i].Rotation, to[i].Rotation, a),
                Vector3.Lerp(from[i].Scale, to[i].Scale, a));
        }
    }

    public static Quaternion ShortestArcSlerp(Quaternion q0, Quaternion q1, float t)
    {
        q0 = NormalizeSafe(q0);
        q1 = NormalizeSafe(q1);
        if (Quaternion.Dot(q0, q1) < 0f)
            q1 = new Quaternion(-q1.X, -q1.Y, -q1.Z, -q1.W);
        return NormalizeSafe(Quaternion.Slerp(q0, q1, t));
    }

    /// <summary>
    /// 定位左闭右开区间 [times[c], times[c + 1])；首帧前返回 (-1 -> 钳位 0)，到达或超过末帧返回 (last -> 钳位 last)。
    /// </summary>
    public static int LocateSegment(float[] times, float t, ref int cursor)
    {
        int n = times.Length;
        if (n <= 1 || t <= times[0])
        {
            cursor = 0;
            return -1;
        }
        int last = n - 1;
        if (t >= times[last])
        {
            cursor = last - 1;
            return last;
        }

        // O(1) cursor fast path: check current interval [c, c+1) and next interval [c+1, c+2).
        int c = cursor;
        if (c >= 0 && c < last)
        {
            if (t >= times[c] && t < times[c + 1])
                return c;
            int next = c + 1;
            if (next < last && t >= times[next] && t < times[next + 1])
            {
                cursor = next;
                return next;
            }
        }

        // Binary search for largest index lo such that times[lo] <= t < times[lo + 1].
        int lo = 0;
        int hi = last - 1;
        while (lo <= hi)
        {
            int mid = lo + ((hi - lo) >> 1);
            if (t < times[mid])
                hi = mid - 1;
            else if (t >= times[mid + 1])
                lo = mid + 1;
            else
            {
                cursor = mid;
                return mid;
            }
        }
        cursor = Math.Clamp(lo, 0, last - 1);
        return cursor;
    }

    public static Vector3 SampleVec3(
        float[] times,
        Vector3[] values,
        AnimationInterpolation interp,
        float time,
        ref int cursor)
    {
        int seg = LocateSegment(times, time, ref cursor);
        if (seg < 0)
            return interp == AnimationInterpolation.CubicSpline ? values[1] : values[0];
        int last = times.Length - 1;
        if (seg >= last)
            return interp == AnimationInterpolation.CubicSpline ? values[last * 3 + 1] : values[last];

        if (interp == AnimationInterpolation.Step)
            return values[seg];

        float t0 = times[seg];
        float t1 = times[seg + 1];
        float dt = t1 - t0;
        if (dt <= 1e-8f)
            return interp == AnimationInterpolation.CubicSpline ? values[seg * 3 + 1] : values[seg];
        float s = (time - t0) / dt;

        if (interp == AnimationInterpolation.Linear)
            return Vector3.Lerp(values[seg], values[seg + 1], s);

        // CubicSpline (glTF 2.0 Appendix C): p(s) = h00*vk + dt*h10*bk + h01*vk1 + dt*h11*ak1
        float s2 = s * s;
        float s3 = s2 * s;
        float h00 = 2f * s3 - 3f * s2 + 1f;
        float h10 = s3 - 2f * s2 + s;
        float h01 = -2f * s3 + 3f * s2;
        float h11 = s3 - s2;

        Vector3 vk = values[seg * 3 + 1];
        Vector3 bk = values[seg * 3 + 2];
        Vector3 ak1 = values[(seg + 1) * 3 + 0];
        Vector3 vk1 = values[(seg + 1) * 3 + 1];
        return (h00 * vk) + ((dt * h10) * bk) + (h01 * vk1) + ((dt * h11) * ak1);
    }

    public static Quaternion SampleQuat(
        float[] times,
        Quaternion[] values,
        AnimationInterpolation interp,
        float time,
        ref int cursor)
    {
        int seg = LocateSegment(times, time, ref cursor);
        if (seg < 0)
            return NormalizeSafe(interp == AnimationInterpolation.CubicSpline ? values[1] : values[0]);
        int last = times.Length - 1;
        if (seg >= last)
            return NormalizeSafe(interp == AnimationInterpolation.CubicSpline ? values[last * 3 + 1] : values[last]);

        if (interp == AnimationInterpolation.Step)
            return NormalizeSafe(values[seg]);

        float t0 = times[seg];
        float t1 = times[seg + 1];
        float dt = t1 - t0;
        if (dt <= 1e-8f)
            return NormalizeSafe(interp == AnimationInterpolation.CubicSpline ? values[seg * 3 + 1] : values[seg]);
        float s = (time - t0) / dt;

        if (interp == AnimationInterpolation.Linear)
            return ShortestArcSlerp(values[seg], values[seg + 1], s);

        // CubicSpline (glTF 2.0 Appendix C): keep original tangent signs, multiply ONLY tangent terms by dt, then normalize.
        float s2 = s * s;
        float s3 = s2 * s;
        float h00 = 2f * s3 - 3f * s2 + 1f;
        float h10 = s3 - 2f * s2 + s;
        float h01 = -2f * s3 + 3f * s2;
        float h11 = s3 - s2;
        float dtH10 = dt * h10;
        float dtH11 = dt * h11;

        Quaternion vk = values[seg * 3 + 1];
        Quaternion bk = values[seg * 3 + 2];
        Quaternion ak1 = values[(seg + 1) * 3 + 0];
        Quaternion vk1 = values[(seg + 1) * 3 + 1];

        var res = new Quaternion(
            h00 * vk.X + dtH10 * bk.X + h01 * vk1.X + dtH11 * ak1.X,
            h00 * vk.Y + dtH10 * bk.Y + h01 * vk1.Y + dtH11 * ak1.Y,
            h00 * vk.Z + dtH10 * bk.Z + h01 * vk1.Z + dtH11 * ak1.Z,
            h00 * vk.W + dtH10 * bk.W + h01 * vk1.W + dtH11 * ak1.W);
        return NormalizeSafe(res);
    }

    private static Quaternion NormalizeSafe(Quaternion q)
    {
        float lenSq = q.LengthSquared();
        if (!float.IsFinite(lenSq) || lenSq < 1e-12f) return Quaternion.Identity;
        return Quaternion.Normalize(q);
    }
}
