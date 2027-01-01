using System;
using System.Numerics;
using Scripting.Managed.Assets;

namespace Cascaded.Animation;

/// <summary>IK 子骨骼旋转与层级校验内部工具（零 GC）。</summary>
internal static class IkChainMath
{
    internal static bool IsFinite(Vector3 v) =>
        float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z);

    internal static bool IsFinite(in Matrix4x4 m) =>
        float.IsFinite(m.M11) && float.IsFinite(m.M12) && float.IsFinite(m.M13) && float.IsFinite(m.M14) &&
        float.IsFinite(m.M21) && float.IsFinite(m.M22) && float.IsFinite(m.M23) && float.IsFinite(m.M24) &&
        float.IsFinite(m.M31) && float.IsFinite(m.M32) && float.IsFinite(m.M33) && float.IsFinite(m.M34) &&
        float.IsFinite(m.M41) && float.IsFinite(m.M42) && float.IsFinite(m.M43) && float.IsFinite(m.M44);

    internal static bool IsAncestor(Skeleton skeleton, int ancestorIdx, int nodeIdx)
    {
        if (ancestorIdx == nodeIdx) return true;
        if (ancestorIdx < 0 || nodeIdx < 0 || nodeIdx >= skeleton.JointCount) return false;
        var parents = skeleton.ParentIndices;
        if (parents == null || nodeIdx >= parents.Length) return false;
        int p = parents[nodeIdx];
        int guard = 0;
        while (p >= 0 && guard++ < skeleton.JointCount)
        {
            if (p == ancestorIdx) return true;
            if (p >= parents.Length) return false;
            p = parents[p];
        }
        return false;
    }

    internal static bool IsDescendantOf(int[] parents, int nodeIdx, int ancestorIdx)
    {
        if (nodeIdx == ancestorIdx) return true;
        if (parents == null || nodeIdx < 0 || nodeIdx >= parents.Length) return false;
        int p = parents[nodeIdx];
        int guard = 0;
        while (p >= 0 && guard++ < parents.Length)
        {
            if (p == ancestorIdx) return true;
            p = parents[p];
        }
        return false;
    }

    internal static Quaternion FromToRotation(Vector3 from, Vector3 to)
    {
        float fromLen = from.Length();
        float toLen = to.Length();
        if (!(fromLen > 1e-8f) || !(toLen > 1e-8f) || !float.IsFinite(fromLen) || !float.IsFinite(toLen))
            return Quaternion.Identity;
        Vector3 f = from / fromLen;
        Vector3 t = to / toLen;
        float dot = Math.Clamp(Vector3.Dot(f, t), -1f, 1f);
        if (dot > 1f - 1e-6f) return Quaternion.Identity;
        if (dot < -1f + 1e-6f)
        {
            Vector3 axis = Vector3.Cross(f, Vector3.UnitX);
            if (axis.LengthSquared() < 1e-8f) axis = Vector3.Cross(f, Vector3.UnitY);
            if (axis.LengthSquared() < 1e-8f) axis = Vector3.Cross(f, Vector3.UnitZ);
            return Quaternion.CreateFromAxisAngle(AnimMath.NormalizeSafe(axis, Vector3.UnitZ), MathF.PI);
        }
        Vector3 cross = Vector3.Cross(f, t);
        return AnimMath.NormalizeSafe(new Quaternion(cross.X, cross.Y, cross.Z, 1f + dot));
    }

    /// <summary>绕模型空间枢轴 pivot 按 q 旋转 jointIdx 及其全部子孙节点（行向量：world' = world * T(-p) * R(q) * T(p)）。</summary>
    internal static void RotateSubtree(Skeleton skeleton, Span<Matrix4x4> boneModelWorlds, int jointIdx, Vector3 pivot, Quaternion q)
    {
        float qLenSq = q.LengthSquared();
        if (!float.IsFinite(qLenSq) || qLenSq < 1e-12f) return;
        q = Quaternion.Normalize(q);
        // 极小角度直接跳过（避免无意义矩阵乘法误差）
        float sinHalfSq = q.X * q.X + q.Y * q.Y + q.Z * q.Z;
        if (sinHalfSq < 1e-14f) return;

        Matrix4x4 rotation = Matrix4x4.CreateTranslation(-pivot) *
                             Matrix4x4.CreateFromQuaternion(q) *
                             Matrix4x4.CreateTranslation(pivot);
        int n = Math.Min(skeleton.JointCount, boneModelWorlds.Length);
        var parents = skeleton.ParentIndices;
        for (int j = jointIdx; j < n; ++j)
        {
            if (j == jointIdx || IsDescendantOf(parents, j, jointIdx))
                boneModelWorlds[j] = boneModelWorlds[j] * rotation;
        }
    }
}

/// <summary>
/// Component-Space 两骨骼解析 IK（ANIM-03 D6）：
/// 余弦定理精确求解上/下肢夹角，极向量决定膝/肘朝向，总长度钳位在
/// [|L1-L2|+eps, (L1+L2)(1-1e-4)] 防奇异共线 NaN；一次子树旋转更新三节关节及末端以下全部子孙节点模型矩阵。
/// </summary>
public static class TwoBoneIK
{
    public static bool Solve(
        Skeleton skeleton,
        Span<Matrix4x4> boneModelWorlds,
        int rootIdx,
        int midIdx,
        int effIdx,
        Vector3 targetModelPos,
        Vector3 poleModelPos,
        float weight = 1f)
    {
        if (skeleton == null) return false;
        int n = skeleton.JointCount;
        if ((uint)rootIdx >= (uint)n || (uint)midIdx >= (uint)n || (uint)effIdx >= (uint)n) return false;
        if (boneModelWorlds.Length < n) return false;
        if (!float.IsFinite(weight)) return false;
        weight = Math.Clamp(weight, 0f, 1f);
        if (weight <= 0f) return true;
        if (!IkChainMath.IsAncestor(skeleton, rootIdx, midIdx) || !IkChainMath.IsAncestor(skeleton, midIdx, effIdx))
            return false;
        if (!IkChainMath.IsFinite(targetModelPos) || !IkChainMath.IsFinite(poleModelPos))
            return false;

        Vector3 pRoot = boneModelWorlds[rootIdx].Translation;
        Vector3 pMid = boneModelWorlds[midIdx].Translation;
        Vector3 pEff = boneModelWorlds[effIdx].Translation;
        if (!IkChainMath.IsFinite(pRoot) || !IkChainMath.IsFinite(pMid) || !IkChainMath.IsFinite(pEff))
            return false;

        Vector3 d1 = pMid - pRoot;
        Vector3 d2 = pEff - pMid;
        float l1 = d1.Length();
        float l2 = d2.Length();
        if (!(l1 > 1e-5f) || !(l2 > 1e-5f) || !float.IsFinite(l1) || !float.IsFinite(l2))
            return false;

        Vector3 toTarget = targetModelPos - pRoot;
        float rawDist = toTarget.Length();
        if (!float.IsFinite(rawDist)) return false;
        float minReach = MathF.Abs(l1 - l2) + 1e-4f;
        float maxReach = (l1 + l2) * (1f - 1e-4f);
        if (minReach > maxReach) minReach = maxReach;
        float dist = Math.Clamp(rawDist, minReach, maxReach);
        Vector3 dir = rawDist > 1e-6f
            ? toTarget / rawDist
            : AnimMath.NormalizeSafe(d1, Vector3.UnitY);
        Vector3 clampedTarget = pRoot + dir * dist;

        // 余弦定理：沿目标方向投影 a 与垂直高度 h 求膝/肘解析位置。
        float a = (l1 * l1 - l2 * l2 + dist * dist) / (2f * dist);
        float hSq = l1 * l1 - a * a;
        float h = hSq > 0f ? MathF.Sqrt(hSq) : 0f;

        Vector3 poleVec = poleModelPos - pRoot;
        Vector3 perp = poleVec - dir * Vector3.Dot(poleVec, dir);
        if (!(perp.LengthSquared() > 1e-10f))
        {
            Vector3 axis = MathF.Abs(dir.Y) < 0.9f ? Vector3.UnitY : Vector3.UnitX;
            perp = axis - dir * Vector3.Dot(axis, dir);
            if (!(perp.LengthSquared() > 1e-10f))
                perp = Vector3.Cross(dir, Vector3.UnitZ);
        }
        perp = AnimMath.NormalizeSafe(perp, Vector3.UnitZ);
        Vector3 kneePos = pRoot + dir * a + perp * h;

        // 第一段：绕 root 把 root->mid 方向对齐到 root->knee。
        Vector3 cur1 = AnimMath.NormalizeSafe(pMid - pRoot, AnimMath.NormalizeSafe(d1, Vector3.UnitY));
        Vector3 want1 = AnimMath.NormalizeSafe(kneePos - pRoot, cur1);
        Quaternion q1 = IkChainMath.FromToRotation(cur1, want1);
        if (weight < 1f) q1 = Quaternion.Slerp(Quaternion.Identity, q1, weight);
        IkChainMath.RotateSubtree(skeleton, boneModelWorlds, rootIdx, pRoot, q1);

        // 第二段：基于旋转后姿态绕 mid 把 mid->eff 方向对齐到 mid->clampedTarget。
        Vector3 pMid2 = boneModelWorlds[midIdx].Translation;
        Vector3 pEff2 = boneModelWorlds[effIdx].Translation;
        Vector3 cur2 = AnimMath.NormalizeSafe(pEff2 - pMid2, AnimMath.NormalizeSafe(d2, Vector3.UnitY));
        Vector3 want2 = AnimMath.NormalizeSafe(clampedTarget - pMid2, cur2);
        Quaternion q2 = IkChainMath.FromToRotation(cur2, want2);
        if (weight < 1f) q2 = Quaternion.Slerp(Quaternion.Identity, q2, weight);
        IkChainMath.RotateSubtree(skeleton, boneModelWorlds, midIdx, pMid2, q2);

        return IkChainMath.IsFinite(boneModelWorlds[rootIdx]) &&
               IkChainMath.IsFinite(boneModelWorlds[midIdx]) &&
               IkChainMath.IsFinite(boneModelWorlds[effIdx]);
    }
}

/// <summary>
/// Component-Space LookAt 求解器（ANIM-03 D6）：将关节前向向量平滑转向目标并钳位在 maxAngleRad 锥内，
/// 级联更新其子骨骼，其余骨骼保持完好。
/// </summary>
public static class LookAtSolver
{
    public static bool Solve(
        Skeleton skeleton,
        Span<Matrix4x4> boneModelWorlds,
        int jointIdx,
        Vector3 targetModelPos,
        Vector3 localForward,
        float maxAngleRad,
        float weight = 1f)
    {
        if (skeleton == null) return false;
        int n = skeleton.JointCount;
        if ((uint)jointIdx >= (uint)n || boneModelWorlds.Length < n) return false;
        if (!float.IsFinite(weight)) return false;
        weight = Math.Clamp(weight, 0f, 1f);
        if (weight <= 0f) return true;
        if (!IkChainMath.IsFinite(targetModelPos) || !IkChainMath.IsFinite(localForward)) return false;
        if (!float.IsFinite(maxAngleRad)) maxAngleRad = 0f;
        maxAngleRad = Math.Clamp(maxAngleRad, 0f, MathF.PI);

        Matrix4x4 world = boneModelWorlds[jointIdx];
        Vector3 pivot = world.Translation;
        if (!float.IsFinite(pivot.X) || !float.IsFinite(pivot.Y) || !float.IsFinite(pivot.Z)) return false;
        Vector3 forward = Vector3.TransformNormal(localForward, world);
        if (!(forward.LengthSquared() > 1e-12f)) return false;
        forward = Vector3.Normalize(forward);

        Vector3 toTarget = targetModelPos - pivot;
        if (!(toTarget.LengthSquared() > 1e-12f)) return false;
        Vector3 desired = Vector3.Normalize(toTarget);

        float dot = Math.Clamp(Vector3.Dot(forward, desired), -1f, 1f);
        float angle = MathF.Acos(dot);
        Quaternion q;
        if (angle <= maxAngleRad + 1e-6f)
        {
            q = IkChainMath.FromToRotation(forward, desired);
        }
        else if (maxAngleRad <= 0f)
        {
            return true;
        }
        else
        {
            Vector3 axis = Vector3.Cross(forward, desired);
            if (!(axis.LengthSquared() > 1e-10f)) return true; // 共线反向：不选不稳定轴
            axis = Vector3.Normalize(axis);
            q = Quaternion.CreateFromAxisAngle(axis, maxAngleRad);
        }
        if (weight < 1f)
            q = Quaternion.Slerp(Quaternion.Identity, q, weight);
        IkChainMath.RotateSubtree(skeleton, boneModelWorlds, jointIdx, pivot, q);
        return IkChainMath.IsFinite(boneModelWorlds[jointIdx]);
    }
}
