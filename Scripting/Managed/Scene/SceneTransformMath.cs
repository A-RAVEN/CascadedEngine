using System;
using System.Collections.Generic;
using System.Numerics;
using Scripting.Generated.Bindings.GraphicsBackend;

namespace Scripting.Managed.Scene;

/// <summary>
/// Single-source-of-truth TRS math shared by Scene hierarchy editing and verified 1:1 against Cascaded.Math3D.
/// Right-handed Y-up, row-vector matrices: Local = S * Rx * Ry * Rz * T, World = Local * ParentWorld.
/// </summary>
public static class SceneTransformMath
{
    public const float MinDeterminant = 1e-8f;
    public const float MinScaleAxis = 1e-6f;
    private const float MinQuaternionLengthSquared = 1e-12f;
    private const double GimbalLockCosThreshold = 1e-6;
    private const float WorldResidualToleranceScale = 1e-3f;

    public static bool IsFinite(Vector3 v) =>
        float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z);

    public static bool IsFinite(float3 v) =>
        float.IsFinite(v.x) && float.IsFinite(v.y) && float.IsFinite(v.z);

    public static bool IsFinite(Quaternion q) =>
        float.IsFinite(q.X) && float.IsFinite(q.Y) && float.IsFinite(q.Z) && float.IsFinite(q.W);

    public static bool IsFinite(Matrix4x4 m) =>
        float.IsFinite(m.M11) && float.IsFinite(m.M12) && float.IsFinite(m.M13) && float.IsFinite(m.M14) &&
        float.IsFinite(m.M21) && float.IsFinite(m.M22) && float.IsFinite(m.M23) && float.IsFinite(m.M24) &&
        float.IsFinite(m.M31) && float.IsFinite(m.M32) && float.IsFinite(m.M33) && float.IsFinite(m.M34) &&
        float.IsFinite(m.M41) && float.IsFinite(m.M42) && float.IsFinite(m.M43) && float.IsFinite(m.M44);

    public static Vector3 ToVector3(float3 v) => new(v.x, v.y, v.z);
    public static float3 ToFloat3(Vector3 v) => SceneValues.Vec(v.X, v.Y, v.Z);

    public static Matrix4x4 CreateModelMatrix(Vector3 position, Vector3 eulerRadians, Vector3 scale) =>
        Matrix4x4.CreateScale(scale)
        * Matrix4x4.CreateRotationX(eulerRadians.X)
        * Matrix4x4.CreateRotationY(eulerRadians.Y)
        * Matrix4x4.CreateRotationZ(eulerRadians.Z)
        * Matrix4x4.CreateTranslation(position);

    public static Quaternion EulerXyzToQuaternion(Vector3 eulerRadians)
    {
        var qx = Quaternion.CreateFromAxisAngle(Vector3.UnitX, eulerRadians.X);
        var qy = Quaternion.CreateFromAxisAngle(Vector3.UnitY, eulerRadians.Y);
        var qz = Quaternion.CreateFromAxisAngle(Vector3.UnitZ, eulerRadians.Z);
        return Quaternion.Normalize(qz * qy * qx);
    }

    public static Vector3 QuaternionToEulerXyz(Quaternion rotation)
    {
        double qx = rotation.X, qy = rotation.Y, qz = rotation.Z, qw = rotation.W;
        double invLen = 1.0 / Math.Sqrt(qx * qx + qy * qy + qz * qz + qw * qw);
        qx *= invLen; qy *= invLen; qz *= invLen; qw *= invLen;

        double xx = qx * qx, yy = qy * qy, zz = qz * qz;
        double xy = qx * qy, xz = qx * qz, yz = qy * qz;
        double wx = qw * qx, wy = qw * qy, wz = qw * qz;

        double m11 = 1.0 - 2.0 * (yy + zz);
        double m12 = 2.0 * (xy + wz);
        double m13 = 2.0 * (xz - wy);
        double m21 = 2.0 * (xy - wz);
        double m22 = 1.0 - 2.0 * (xx + zz);
        double m23 = 2.0 * (yz + wx);
        double m33 = 1.0 - 2.0 * (xx + yy);

        double sinY = -m13;
        double cosY = Math.Sqrt(m11 * m11 + m12 * m12);
        double y = Math.Atan2(sinY, cosY);
        double x, z;
        if (cosY > GimbalLockCosThreshold)
        {
            x = Math.Atan2(m23, m33);
            z = Math.Atan2(m12, m11);
        }
        else
        {
            z = 0.0;
            x = sinY > 0.0 ? Math.Atan2(m21, m22) : Math.Atan2(-m21, m22);
        }
        return new Vector3((float)x, (float)y, (float)z);
    }

    public static bool TryDecomposeTransform(
        Matrix4x4 matrix,
        out Vector3 position,
        out Vector3 rotationRadians,
        out Vector3 scale,
        out string error)
    {
        position = Vector3.Zero;
        rotationRadians = Vector3.Zero;
        scale = Vector3.One;
        error = null;
        if (!IsFinite(matrix))
        {
            error = "变换矩阵包含非有限值。";
            return false;
        }
        if (!Matrix4x4.Decompose(matrix, out var decScale, out var decRot, out var decPos) ||
            !IsFinite(decScale) || !IsFinite(decRot) || !IsFinite(decPos))
        {
            error = "变换矩阵无法分解为有限的 TRS 分量。";
            return false;
        }
        if (MathF.Abs(decScale.X) <= MinScaleAxis ||
            MathF.Abs(decScale.Y) <= MinScaleAxis ||
            MathF.Abs(decScale.Z) <= MinScaleAxis)
        {
            error = $"变换矩阵存在退化缩放轴 ({decScale.X}, {decScale.Y}, {decScale.Z})。";
            return false;
        }
        float rotLenSq = decRot.LengthSquared();
        if (!float.IsFinite(rotLenSq) || rotLenSq < MinQuaternionLengthSquared)
        {
            error = "分解得到的旋转四元数退化。";
            return false;
        }
        var euler = QuaternionToEulerXyz(Quaternion.Normalize(decRot));
        if (!IsFinite(euler))
        {
            error = "提取得到的欧拉角非有限。";
            return false;
        }
        position = decPos;
        rotationRadians = euler;
        scale = decScale;
        return true;
    }

    public static float MaxMatrixResidual(Matrix4x4 a, Matrix4x4 b)
    {
        float m = 0f;
        m = MathF.Max(m, MathF.Abs(a.M11 - b.M11));
        m = MathF.Max(m, MathF.Abs(a.M12 - b.M12));
        m = MathF.Max(m, MathF.Abs(a.M13 - b.M13));
        m = MathF.Max(m, MathF.Abs(a.M14 - b.M14));
        m = MathF.Max(m, MathF.Abs(a.M21 - b.M21));
        m = MathF.Max(m, MathF.Abs(a.M22 - b.M22));
        m = MathF.Max(m, MathF.Abs(a.M23 - b.M23));
        m = MathF.Max(m, MathF.Abs(a.M24 - b.M24));
        m = MathF.Max(m, MathF.Abs(a.M31 - b.M31));
        m = MathF.Max(m, MathF.Abs(a.M32 - b.M32));
        m = MathF.Max(m, MathF.Abs(a.M33 - b.M33));
        m = MathF.Max(m, MathF.Abs(a.M34 - b.M34));
        m = MathF.Max(m, MathF.Abs(a.M41 - b.M41));
        m = MathF.Max(m, MathF.Abs(a.M42 - b.M42));
        m = MathF.Max(m, MathF.Abs(a.M43 - b.M43));
        m = MathF.Max(m, MathF.Abs(a.M44 - b.M44));
        return m;
    }

    private static float MaxAbsElement(Matrix4x4 a)
    {
        float m = 0f;
        m = MathF.Max(m, MathF.Abs(a.M11)); m = MathF.Max(m, MathF.Abs(a.M12)); m = MathF.Max(m, MathF.Abs(a.M13)); m = MathF.Max(m, MathF.Abs(a.M14));
        m = MathF.Max(m, MathF.Abs(a.M21)); m = MathF.Max(m, MathF.Abs(a.M22)); m = MathF.Max(m, MathF.Abs(a.M23)); m = MathF.Max(m, MathF.Abs(a.M24));
        m = MathF.Max(m, MathF.Abs(a.M31)); m = MathF.Max(m, MathF.Abs(a.M32)); m = MathF.Max(m, MathF.Abs(a.M33)); m = MathF.Max(m, MathF.Abs(a.M34));
        m = MathF.Max(m, MathF.Abs(a.M41)); m = MathF.Max(m, MathF.Abs(a.M42)); m = MathF.Max(m, MathF.Abs(a.M43)); m = MathF.Max(m, MathF.Abs(a.M44));
        return m;
    }

    /// <summary>
    /// Iterative O(N) world-matrix solver for all entities in a scene.
    /// Safely breaks cycles, self-references, missing parents, and non-finite transforms.
    /// </summary>
    public static Dictionary<string, Matrix4x4> SolveWorldMatrices(Scene scene)
    {
        int count = scene?.Entities?.Count ?? 0;
        var worlds = new Dictionary<string, Matrix4x4>(count, StringComparer.Ordinal);
        if (count == 0) return worlds;

        var entities = new List<Entity>(count);
        var locals = new List<Matrix4x4>(count);
        var parentIds = new List<string>(count);
        var indexById = new Dictionary<string, int>(count, StringComparer.Ordinal);

        for (int i = 0; i < count; ++i)
        {
            var e = scene.Entities[i];
            if (e == null || string.IsNullOrEmpty(e.Id) || indexById.ContainsKey(e.Id))
                continue;
            var t = e.Transform ?? Transform.Identity();
            var pos = ToVector3(t.Position);
            var rot = ToVector3(t.Rotation);
            var scl = ToVector3(t.Scale);
            Matrix4x4 local = IsFinite(pos) && IsFinite(rot) && IsFinite(scl)
                ? CreateModelMatrix(pos, rot, scl)
                : Matrix4x4.Identity;
            if (!IsFinite(local)) local = Matrix4x4.Identity;

            indexById.Add(e.Id, entities.Count);
            entities.Add(e);
            locals.Add(local);
            parentIds.Add(SceneParentLinks.ReadParentId(e));
        }

        int n = entities.Count;
        var solved = new Matrix4x4[n];
        var state = new byte[n]; // 0=unvisited, 1=visiting, 2=done
        var chain = new List<int>();

        for (int start = 0; start < n; ++start)
        {
            if (state[start] == 2) continue;
            chain.Clear();
            int cur = start;
            Matrix4x4 baseWorld = Matrix4x4.Identity;

            while (true)
            {
                chain.Add(cur);
                state[cur] = 1;
                string pid = parentIds[cur];
                if (string.IsNullOrEmpty(pid) ||
                    string.Equals(pid, entities[cur].Id, StringComparison.Ordinal) ||
                    !indexById.TryGetValue(pid, out int pIdx))
                {
                    baseWorld = Matrix4x4.Identity;
                    break;
                }
                if (state[pIdx] == 2)
                {
                    baseWorld = solved[pIdx];
                    break;
                }
                if (state[pIdx] == 1)
                {
                    baseWorld = Matrix4x4.Identity;
                    break;
                }
                cur = pIdx;
            }

            Matrix4x4 pw = baseWorld;
            for (int k = chain.Count - 1; k >= 0; --k)
            {
                int idx = chain[k];
                Matrix4x4 w = locals[idx] * pw;
                if (!IsFinite(w)) w = locals[idx];
                solved[idx] = w;
                worlds[entities[idx].Id] = w;
                state[idx] = 2;
                pw = w;
            }
        }

        return worlds;
    }

    /// <summary>
    /// Computes exact local TRS to keep entityId's world pose when reparented under newParentId (empty = root).
    /// Rejects singular/degenerate parent matrices AND unrepresentable shear induced by non-uniform scale + rotation
    /// by checking reconstructed world matrix residual.
    /// </summary>
    public static bool TryComputeLocalTransformForReparent(
        Scene scene,
        string entityId,
        string newParentId,
        out float3 localPosition,
        out float3 localRotation,
        out float3 localScale,
        out string error)
    {
        localPosition = default;
        localRotation = default;
        localScale = SceneValues.Vec(1f, 1f, 1f);
        error = null;

        if (scene == null || string.IsNullOrEmpty(entityId))
        {
            error = "无效的场景或实体 ID。";
            return false;
        }
        var target = scene.FindEntity(entityId);
        if (target == null)
        {
            error = $"找不到实体 '{entityId}'。";
            return false;
        }

        string normParent = SceneParentLinks.NormalizeParentId(newParentId);

        // Explicitly verify finite local TRS on target and both ancestor chains before solving world matrices.
        static bool HasFiniteLocalChain(Scene s, string startId, out string badName)
        {
            badName = null;
            var visited = new HashSet<string>(StringComparer.Ordinal);
            string cur = startId;
            while (!string.IsNullOrEmpty(cur) && visited.Add(cur))
            {
                var e = s.FindEntity(cur);
                if (e == null) break;
                var t = e.Transform;
                if (t != null && (!IsFinite(t.Position) || !IsFinite(t.Rotation) || !IsFinite(t.Scale)))
                {
                    badName = string.IsNullOrEmpty(e.Name) ? e.Id : e.Name;
                    return false;
                }
                cur = SceneParentLinks.ReadParentId(e);
            }
            return true;
        }
        if (!HasFiniteLocalChain(scene, entityId, out string badChildChain))
        {
            error = $"实体 '{badChildChain}' 变换包含非有限数值，无法保持世界位姿。";
            return false;
        }
        if (!string.IsNullOrEmpty(normParent) && !HasFiniteLocalChain(scene, normParent, out string badParentChain))
        {
            error = $"目标父链实体 '{badParentChain}' 变换包含非有限数值，无法保持世界位姿。";
            return false;
        }

        var worlds = SolveWorldMatrices(scene);
        if (!worlds.TryGetValue(entityId, out var childWorld) || !IsFinite(childWorld))
        {
            error = $"无法求解实体 '{target.Name}' 的世界矩阵。";
            return false;
        }

        Matrix4x4 parentWorld = Matrix4x4.Identity;
        if (!string.IsNullOrEmpty(normParent))
        {
            if (!worlds.TryGetValue(normParent, out parentWorld) || !IsFinite(parentWorld))
            {
                error = $"无法求解目标父实体 '{normParent}' 的世界矩阵。";
                return false;
            }
        }

        float det = parentWorld.GetDeterminant();
        if (!float.IsFinite(det) || MathF.Abs(det) <= MinDeterminant ||
            !Matrix4x4.Invert(parentWorld, out var invParent) || !IsFinite(invParent))
        {
            error = "目标父实体世界矩阵奇异不可逆，无法保持世界位姿（可取消勾选“保持世界位姿”按本地坐标挂接）。";
            return false;
        }

        Matrix4x4 nextLocal = childWorld * invParent;
        if (!TryDecomposeTransform(nextLocal, out var decPos, out var decRot, out var decScale, out string decErr))
        {
            error = $"无法保持世界位姿：{decErr}（可取消勾选“保持世界位姿”按本地坐标挂接）。";
            return false;
        }

        Matrix4x4 recomposedWorld = CreateModelMatrix(decPos, decRot, decScale) * parentWorld;
        if (!IsFinite(recomposedWorld))
        {
            error = "重构世界矩阵非有限，无法保持世界位姿。";
            return false;
        }
        float residual = MaxMatrixResidual(recomposedWorld, childWorld);
        float tol = WorldResidualToleranceScale * MathF.Max(1.0f, MaxAbsElement(childWorld));
        if (residual > tol)
        {
            error = $"目标父级非均匀缩放与旋转叠加产生不可用 TRS 精确表示的剪切（误差 {residual:0.####}），已拒绝保持世界位姿（可取消勾选后按本地坐标挂接）。";
            return false;
        }

        localPosition = ToFloat3(decPos);
        localRotation = ToFloat3(decRot);
        localScale = ToFloat3(decScale);
        return true;
    }
}
