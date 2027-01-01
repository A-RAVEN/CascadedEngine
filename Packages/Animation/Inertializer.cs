using System;
using System.Numerics;

namespace Cascaded.Animation;

/// <summary>
/// 惯性化过渡（ANIM-03 D5 / Inertialization）：
/// - 位于姿态管道下游，固定 O(JointCount) 内存、稳态 0 B GC；
/// - 上游状态切换或 Montage 打断只需调用一次 <see cref="Request(float)"/>；
/// - 下一帧收到新目标姿态后一次性计算初始偏移 x0 = 上一次输出姿态 - 新目标姿态
///   （旋转为最短半球轴角向量）与初始速度 v0，并以五次多项式（满足 t=0 位置/一阶导连续、
///   t=d 位置/一阶导/二阶导全为 0）平滑衰减归零；按 x0·v0 &lt; 0 的分量钳位有效时长防止过冲；
/// - 衰减过程中再次 Request 时以当前已衰减混合姿态作为新起点重算，
///   高频连续打断永远只有 1 条活跃分支、零混合树嵌套。
/// 所有输出旋转严格归一化且有限。
/// </summary>
public sealed class Inertializer
{
    public const float DefaultMaxAngularSpeed = 20f;

    private int m_jointCount;
    private JointLocalPose[] m_lastOutput = Array.Empty<JointLocalPose>();
    private JointLocalPose[] m_lastTarget = Array.Empty<JointLocalPose>();
    private Vector3[] m_outVelT = Array.Empty<Vector3>();
    private Vector3[] m_outVelR = Array.Empty<Vector3>();
    private Vector3[] m_outVelS = Array.Empty<Vector3>();
    private Vector3[] m_x0T = Array.Empty<Vector3>();
    private Vector3[] m_x0R = Array.Empty<Vector3>();
    private Vector3[] m_x0S = Array.Empty<Vector3>();
    private Vector3[] m_v0T = Array.Empty<Vector3>();
    private Vector3[] m_v0R = Array.Empty<Vector3>();
    private Vector3[] m_v0S = Array.Empty<Vector3>();

    private bool m_hasLastOutput;
    private bool m_active;
    private bool m_pending;
    private float m_pendingDuration;
    private float m_duration;
    private float m_elapsed;
    private int m_transitionCount;

    /// <summary>有限差分角速度钳位（rad/s），防止瞬移炸裂。</summary>
    public float MaxAngularSpeed { get; set; } = DefaultMaxAngularSpeed;

    public int JointCount => m_jointCount;
    public bool IsActive => m_active;
    public bool HasPendingRequest => m_pending;
    public float Duration => m_duration;
    public float Elapsed => m_elapsed;
    public float Remaining => m_active ? MathF.Max(0f, m_duration - m_elapsed) : 0f;
    public float Progress => m_active && m_duration > 0f ? Math.Clamp(m_elapsed / m_duration, 0f, 1f) : (m_active ? 1f : 0f);
    public int TransitionCount => m_transitionCount;

    /// <summary>预分配关节数缓冲（仅扩容时分配，稳态零 GC）。</summary>
    public void EnsureCapacity(int jointCount)
    {
        if (jointCount <= m_jointCount) return;
        m_lastOutput = new JointLocalPose[jointCount];
        m_lastTarget = new JointLocalPose[jointCount];
        m_outVelT = new Vector3[jointCount];
        m_outVelR = new Vector3[jointCount];
        m_outVelS = new Vector3[jointCount];
        m_x0T = new Vector3[jointCount];
        m_x0R = new Vector3[jointCount];
        m_x0S = new Vector3[jointCount];
        m_v0T = new Vector3[jointCount];
        m_v0R = new Vector3[jointCount];
        m_v0S = new Vector3[jointCount];
        m_jointCount = jointCount;
    }

    /// <summary>请求惯性化过渡（可在任意帧、任意频率调用；仅记录一次请求，不分配任何对象）。</summary>
    public void Request(float duration)
    {
        m_pending = true;
        m_pendingDuration = float.IsFinite(duration) && duration > 0f ? duration : 0f;
    }

    public void Reset()
    {
        m_active = false;
        m_pending = false;
        m_elapsed = 0f;
        m_duration = 0f;
        m_hasLastOutput = false;
        if (m_jointCount > 0)
        {
            Array.Clear(m_outVelT, 0, m_jointCount);
            Array.Clear(m_outVelR, 0, m_jointCount);
            Array.Clear(m_outVelS, 0, m_jointCount);
        }
    }

    /// <summary>
    /// 推进一帧惯性化衰减：targetPose 为目标姿态，dstPose 为叠加惯性偏移后的输出姿态（可与 targetPose 重叠）。
    /// 热路径零 GC 分配。
    /// </summary>
    public void Update(ReadOnlySpan<JointLocalPose> targetPose, float deltaSeconds, Span<JointLocalPose> dstPose)
    {
        int n = Math.Min(Math.Min(targetPose.Length, dstPose.Length), m_jointCount);
        if (n <= 0) return;
        float dt = float.IsFinite(deltaSeconds) && deltaSeconds > 0f ? deltaSeconds : 0f;

        if (m_pending)
        {
            m_pending = false;
            float requested = m_pendingDuration;
            if (requested <= 1e-6f || !m_hasLastOutput)
            {
                m_active = false;
                m_duration = 0f;
                m_elapsed = 0f;
            }
            else
            {
                float effective = requested;
                for (int j = 0; j < n; ++j)
                {
                    JointLocalPose prev = m_lastOutput[j];
                    JointLocalPose target = targetPose[j];
                    Vector3 x0T = prev.Translation - target.Translation;
                    Vector3 x0S = prev.Scale - target.Scale;
                    Vector3 x0R = AnimMath.ToRotationVector(AnimMath.DeltaRow(prev.Rotation, target.Rotation));
                    Vector3 v0T = CleanVector(m_outVelT[j]);
                    Vector3 v0R = CleanVector(m_outVelR[j]);
                    Vector3 v0S = CleanVector(m_outVelS[j]);
                    m_x0T[j] = x0T;
                    m_x0R[j] = x0R;
                    m_x0S[j] = x0S;
                    m_v0T[j] = v0T;
                    m_v0R[j] = v0R;
                    m_v0S[j] = v0S;
                    effective = ClampDurationForVector(effective, x0T, v0T);
                    effective = ClampDurationForVector(effective, x0R, v0R);
                    effective = ClampDurationForVector(effective, x0S, v0S);
                }
                if (!float.IsFinite(effective) || effective < 1e-4f) effective = 1e-4f;
                m_duration = effective;
                m_elapsed = 0f;
                m_active = true;
                m_transitionCount++;
            }
        }

        if (dt > 0f && m_active)
        {
            m_elapsed += dt;
            if (m_elapsed >= m_duration)
            {
                m_active = false;
                m_elapsed = m_duration;
            }
        }

        if (m_active && m_duration > 0f)
        {
            float t = Math.Clamp(m_elapsed / m_duration, 0f, 1f);
            float t2 = t * t;
            float t3 = t2 * t;
            float t4 = t3 * t;
            float t5 = t4 * t;
            // 五次多项式基函数：满足 x(0)=x0, x'(0)=v0, x''(0)=0, x(d)=x'(d)=x''(d)=0。
            float h0 = 1f - 10f * t3 + 15f * t4 - 6f * t5;
            float h1 = t - 6f * t3 + 8f * t4 - 3f * t5;
            float dH1 = m_duration * h1;
            for (int j = 0; j < n; ++j)
            {
                JointLocalPose target = targetPose[j];
                Vector3 offT = m_x0T[j] * h0 + m_v0T[j] * dH1;
                Vector3 offS = m_x0S[j] * h0 + m_v0S[j] * dH1;
                Vector3 offR = m_x0R[j] * h0 + m_v0R[j] * dH1;
                Vector3 tr = target.Translation + offT;
                Vector3 sc = target.Scale + offS;
                Quaternion rot = AnimMath.NormalizeSafe(
                    AnimMath.RowMul(AnimMath.FromRotationVector(offR), AnimMath.NormalizeSafe(target.Rotation)));
                if (!IsFinite(tr)) tr = target.Translation;
                if (!IsFinite(sc)) sc = target.Scale;
                dstPose[j] = new JointLocalPose(tr, rot, sc);
            }
        }
        else
        {
            for (int j = 0; j < n; ++j)
            {
                JointLocalPose target = targetPose[j];
                dstPose[j] = new JointLocalPose(
                    target.Translation,
                    AnimMath.NormalizeSafe(target.Rotation),
                    target.Scale);
            }
        }

        if (dt > 0f)
        {
            float maxAng = float.IsFinite(MaxAngularSpeed) && MaxAngularSpeed > 0f ? MaxAngularSpeed : DefaultMaxAngularSpeed;
            float invDt = 1f / dt;
            for (int j = 0; j < n; ++j)
            {
                JointLocalPose outPose = dstPose[j];
                if (!m_hasLastOutput)
                {
                    m_outVelT[j] = Vector3.Zero;
                    m_outVelS[j] = Vector3.Zero;
                    m_outVelR[j] = Vector3.Zero;
                }
                else
                {
                    JointLocalPose prevOut = m_lastOutput[j];
                    Vector3 vT = CleanVector((outPose.Translation - prevOut.Translation) * invDt);
                    Vector3 vS = CleanVector((outPose.Scale - prevOut.Scale) * invDt);
                    Vector3 vR = CleanVector(AnimMath.ToRotationVector(AnimMath.DeltaRow(outPose.Rotation, prevOut.Rotation)) * invDt);
                    float ang = vR.Length();
                    if (!float.IsFinite(ang)) vR = Vector3.Zero;
                    else if (ang > maxAng) vR *= maxAng / ang;
                    m_outVelT[j] = vT;
                    m_outVelS[j] = vS;
                    m_outVelR[j] = vR;
                }
                m_lastOutput[j] = outPose;
                m_lastTarget[j] = targetPose[j];
            }
            m_hasLastOutput = true;
        }
        else if (!m_hasLastOutput)
        {
            for (int j = 0; j < n; ++j)
            {
                JointLocalPose outPose = dstPose[j];
                m_lastOutput[j] = outPose;
                m_lastTarget[j] = targetPose[j];
                m_outVelT[j] = Vector3.Zero;
                m_outVelS[j] = Vector3.Zero;
                m_outVelR[j] = Vector3.Zero;
            }
            m_hasLastOutput = true;
        }
    }

    private static float ClampDurationForVector(float duration, Vector3 x, Vector3 v)
    {
        float d = duration;
        d = ClampAxis(d, x.X, v.X);
        d = ClampAxis(d, x.Y, v.Y);
        d = ClampAxis(d, x.Z, v.Z);
        return d;
    }

    private static float ClampAxis(float duration, float x, float v)
    {
        if (!float.IsFinite(x) || !float.IsFinite(v)) return duration;
        if (x * v < 0f)
        {
            float bound = -5f * x / v;
            if (float.IsFinite(bound) && bound > 0f && bound < duration)
                return bound;
        }
        return duration;
    }

    private static Vector3 CleanVector(Vector3 v) =>
        float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z) ? v : Vector3.Zero;

    private static bool IsFinite(Vector3 v) =>
        float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z);
}
