using System;
using System.Collections.Generic;
using System.Numerics;

namespace Cascaded.Math3D;

/// <summary>
/// Pure-math input node for solving 3D parent-child transform hierarchies.
/// Uses Space3D conventions: right-handed Y-up, Euler XYZ in radians, row-vector matrices.
/// </summary>
public readonly record struct TransformNodeInput(
    string Id,
    string ParentId,
    Vector3 Position,
    Vector3 RotationRadians,
    Vector3 Scale);

public enum HierarchyDiagnosticKind
{
    DuplicateEntityId,
    SelfReference,
    Cycle,
    MissingParent,
    NonFiniteTransform
}

public readonly record struct HierarchyDiagnostic(
    HierarchyDiagnosticKind Kind,
    string EntityId,
    string ParentId,
    string Message);

public readonly record struct ReparentResult(
    string EntityId,
    string NewParentId,
    Vector3 LocalPosition,
    Vector3 LocalRotationRadians,
    Vector3 LocalScale,
    string? Error);

public sealed class TransformHierarchyResult
{
    public IReadOnlyDictionary<string, Matrix4x4> WorldMatrices { get; }
    public IReadOnlyDictionary<string, Matrix4x4> LocalMatrices { get; }
    public IReadOnlyDictionary<string, Matrix4x4> ParentWorldMatrices { get; }
    public IReadOnlyList<HierarchyDiagnostic> Diagnostics { get; }
    public bool HasDiagnostics => Diagnostics.Count > 0;

    internal TransformHierarchyResult(
        Dictionary<string, Matrix4x4> worldMatrices,
        Dictionary<string, Matrix4x4> localMatrices,
        Dictionary<string, Matrix4x4> parentWorldMatrices,
        List<HierarchyDiagnostic> diagnostics)
    {
        WorldMatrices = worldMatrices;
        LocalMatrices = localMatrices;
        ParentWorldMatrices = parentWorldMatrices;
        Diagnostics = diagnostics;
    }

    public bool TryGetWorldMatrix(string entityId, out Matrix4x4 matrix)
    {
        if (entityId != null && WorldMatrices.TryGetValue(entityId, out matrix))
            return true;
        matrix = Matrix4x4.Identity;
        return false;
    }

    /// <summary>
    /// Returns the effective acyclic parent world matrix used when solving entityId
    /// (Matrix4x4.Identity for roots, missing parents, self-references, or broken cycle edges).
    /// Guaranteed never to incorporate entityId's own local transform or scale.
    /// </summary>
    public bool TryGetParentWorldMatrix(string entityId, out Matrix4x4 parentWorld)
    {
        if (entityId != null && ParentWorldMatrices.TryGetValue(entityId, out parentWorld))
            return true;
        parentWorld = Matrix4x4.Identity;
        return false;
    }

    public bool TryGetWorldPose(string entityId, out RigidPose3D pose, out string? error)
    {
        if (!TryGetWorldMatrix(entityId, out var matrix))
        {
            pose = RigidPose3D.Identity;
            error = $"Entity '{entityId}' was not found in solved transform hierarchy.";
            return false;
        }
        return TransformHierarchy3D.TryExtractWorldPose(matrix, out pose, out error);
    }
}

/// <summary>
/// Iterative, stack-safe 3D parent-child transform solver built on Space3D conventions.
/// Row-vector composition: World(child) = Local(child) * World(parent).
/// Guarantees O(N) runtime, cycle/self-reference/missing-parent diagnostics, and zero NaN propagation.
/// </summary>
public static class TransformHierarchy3D
{
    private const float MinDeterminant = 1e-8f;
    private const float MinScaleAxis = 1e-6f;

    public static bool IsFinite(Matrix4x4 m) =>
        float.IsFinite(m.M11) && float.IsFinite(m.M12) && float.IsFinite(m.M13) && float.IsFinite(m.M14) &&
        float.IsFinite(m.M21) && float.IsFinite(m.M22) && float.IsFinite(m.M23) && float.IsFinite(m.M24) &&
        float.IsFinite(m.M31) && float.IsFinite(m.M32) && float.IsFinite(m.M33) && float.IsFinite(m.M34) &&
        float.IsFinite(m.M41) && float.IsFinite(m.M42) && float.IsFinite(m.M43) && float.IsFinite(m.M44);

    public static string NormalizeParentId(string parentId) =>
        string.IsNullOrWhiteSpace(parentId) ? string.Empty : parentId.Trim();

    public static TransformHierarchyResult Solve(IReadOnlyList<TransformNodeInput> nodes)
    {
        int count = nodes?.Count ?? 0;
        var worldMap = new Dictionary<string, Matrix4x4>(count, StringComparer.Ordinal);
        var localMap = new Dictionary<string, Matrix4x4>(count, StringComparer.Ordinal);
        var parentWorldMap = new Dictionary<string, Matrix4x4>(count, StringComparer.Ordinal);
        var diagnostics = new List<HierarchyDiagnostic>();
        if (nodes == null || nodes.Count == 0)
            return new TransformHierarchyResult(worldMap, localMap, parentWorldMap, diagnostics);

        var indexById = new Dictionary<string, int>(count, StringComparer.Ordinal);
        var uniqueNodes = new List<TransformNodeInput>(count);
        var locals = new List<Matrix4x4>(count);
        for (int i = 0; i < count; ++i)
        {
            var node = nodes[i];
            if (string.IsNullOrEmpty(node.Id))
            {
                diagnostics.Add(new(HierarchyDiagnosticKind.NonFiniteTransform, string.Empty, string.Empty,
                    $"Transform node at index {i} has an empty Id."));
                continue;
            }
            if (indexById.ContainsKey(node.Id))
            {
                diagnostics.Add(new(HierarchyDiagnosticKind.DuplicateEntityId, node.Id, NormalizeParentId(node.ParentId),
                    $"Duplicate entity Id '{node.Id}' ignored during transform hierarchy solve."));
                continue;
            }
            Matrix4x4 local;
            if (Space3D.IsFinite(node.Position) && Space3D.IsFinite(node.RotationRadians) && Space3D.IsFinite(node.Scale))
            {
                local = Space3D.CreateModelMatrix(node.Position, node.RotationRadians, node.Scale);
                if (!IsFinite(local))
                {
                    diagnostics.Add(new(HierarchyDiagnosticKind.NonFiniteTransform, node.Id, NormalizeParentId(node.ParentId),
                        $"Entity '{node.Id}' produced a non-finite local transform; falling back to identity."));
                    local = Matrix4x4.Identity;
                }
            }
            else
            {
                diagnostics.Add(new(HierarchyDiagnosticKind.NonFiniteTransform, node.Id, NormalizeParentId(node.ParentId),
                    $"Entity '{node.Id}' has non-finite local transform components; falling back to identity."));
                local = Matrix4x4.Identity;
            }
            indexById.Add(node.Id, uniqueNodes.Count);
            uniqueNodes.Add(node);
            locals.Add(local);
            localMap[node.Id] = local;
        }

        int n = uniqueNodes.Count;
        var worlds = new Matrix4x4[n];
        // 0 = unvisited, 1 = visiting (on active chain), 2 = solved
        var visitState = new byte[n];
        var chain = new List<int>();
        var chainPos = new Dictionary<int, int>();

        for (int start = 0; start < n; ++start)
        {
            if (visitState[start] == 2) continue;

            chain.Clear();
            chainPos.Clear();
            int cur = start;
            Matrix4x4 baseWorld = Matrix4x4.Identity;

            while (true)
            {
                chainPos[cur] = chain.Count;
                chain.Add(cur);
                visitState[cur] = 1;

                var node = uniqueNodes[cur];
                string parentId = NormalizeParentId(node.ParentId);
                if (parentId.Length == 0)
                {
                    baseWorld = Matrix4x4.Identity;
                    break;
                }
                if (string.Equals(parentId, node.Id, StringComparison.Ordinal))
                {
                    diagnostics.Add(new(HierarchyDiagnosticKind.SelfReference, node.Id, parentId,
                        $"Entity '{node.Id}' references itself as parent; falling back to root transform."));
                    baseWorld = Matrix4x4.Identity;
                    break;
                }
                if (!indexById.TryGetValue(parentId, out int parentIdx))
                {
                    diagnostics.Add(new(HierarchyDiagnosticKind.MissingParent, node.Id, parentId,
                        $"Entity '{node.Id}' references missing parent '{parentId}'; falling back to root transform."));
                    baseWorld = Matrix4x4.Identity;
                    break;
                }
                if (visitState[parentIdx] == 2)
                {
                    baseWorld = worlds[parentIdx];
                    break;
                }
                if (visitState[parentIdx] == 1)
                {
                    int cycleStart = chainPos[parentIdx];
                    var cycleIds = new List<string>(chain.Count - cycleStart + 1);
                    for (int c = cycleStart; c < chain.Count; ++c)
                        cycleIds.Add(uniqueNodes[chain[c]].Id);
                    cycleIds.Add(uniqueNodes[parentIdx].Id);
                    string cycleText = string.Join(" -> ", cycleIds);
                    diagnostics.Add(new(HierarchyDiagnosticKind.Cycle, node.Id, parentId,
                        $"Transform parent cycle detected ({cycleText}); breaking edge '{node.Id}' -> '{parentId}'."));
                    baseWorld = Matrix4x4.Identity;
                    break;
                }
                cur = parentIdx;
            }

            // Unwind parent-before-child so World(child) = Local(child) * World(parent).
            Matrix4x4 parentWorld = baseWorld;
            for (int k = chain.Count - 1; k >= 0; --k)
            {
                int idx = chain[k];
                parentWorldMap[uniqueNodes[idx].Id] = parentWorld;
                Matrix4x4 solved = locals[idx] * parentWorld;
                if (!IsFinite(solved))
                {
                    diagnostics.Add(new(HierarchyDiagnosticKind.NonFiniteTransform, uniqueNodes[idx].Id,
                        NormalizeParentId(uniqueNodes[idx].ParentId),
                        $"Entity '{uniqueNodes[idx].Id}' world matrix overflowed to non-finite; falling back to local matrix."));
                    solved = locals[idx];
                    parentWorldMap[uniqueNodes[idx].Id] = Matrix4x4.Identity;
                }
                worlds[idx] = solved;
                worldMap[uniqueNodes[idx].Id] = solved;
                visitState[idx] = 2;
                parentWorld = solved;
            }
        }

        return new TransformHierarchyResult(worldMap, localMap, parentWorldMap, diagnostics);
    }

    public static bool TryExtractWorldPose(Matrix4x4 worldMatrix, out RigidPose3D pose, out string? error)
    {
        pose = RigidPose3D.Identity;
        error = null;
        if (!IsFinite(worldMatrix))
        {
            error = "World matrix contains non-finite values.";
            return false;
        }
        var position = new Vector3(worldMatrix.M41, worldMatrix.M42, worldMatrix.M43);
        var row0 = new Vector3(worldMatrix.M11, worldMatrix.M12, worldMatrix.M13);
        var row1 = new Vector3(worldMatrix.M21, worldMatrix.M22, worldMatrix.M23);
        var row2 = new Vector3(worldMatrix.M31, worldMatrix.M32, worldMatrix.M33);
        float sx = row0.Length();
        float sy = row1.Length();
        float sz = row2.Length();
        if (sx <= MinScaleAxis || sy <= MinScaleAxis || sz <= MinScaleAxis)
        {
            error = $"World matrix has degenerate scale ({sx}, {sy}, {sz}); cannot extract rigid pose.";
            return false;
        }
        // Orthonormalize right-handed basis (Gram-Schmidt) so shear/non-uniform scale still yields a valid unit rotation.
        var x = row0 / sx;
        var y = row1 - Vector3.Dot(row1, x) * x;
        float yLen = y.Length();
        if (yLen <= MinScaleAxis)
        {
            error = "World matrix basis axes are collinear; cannot extract rigid pose.";
            return false;
        }
        y /= yLen;
        var z = Vector3.Cross(x, y);
        float zLen = z.Length();
        if (zLen <= MinScaleAxis)
        {
            error = "World matrix basis axes are degenerate; cannot extract rigid pose.";
            return false;
        }
        z /= zLen;

        var rotMatrix = new Matrix4x4(
            x.X, x.Y, x.Z, 0f,
            y.X, y.Y, y.Z, 0f,
            z.X, z.Y, z.Z, 0f,
            0f, 0f, 0f, 1f);
        var q = Quaternion.CreateFromRotationMatrix(rotMatrix);
        if (!Space3D.IsFinite(q) || q.LengthSquared() < 1e-12f)
        {
            error = "Failed to extract a valid quaternion from world matrix.";
            return false;
        }
        pose = new RigidPose3D(position, Quaternion.Normalize(q));
        return true;
    }

    public static bool TryDecomposeTransform(
        Matrix4x4 matrix,
        out Vector3 position,
        out Vector3 rotationRadians,
        out Vector3 scale,
        out string? error)
    {
        position = Vector3.Zero;
        rotationRadians = Vector3.Zero;
        scale = Vector3.One;
        error = null;
        if (!IsFinite(matrix))
        {
            error = "Transform matrix contains non-finite values.";
            return false;
        }
        if (!Matrix4x4.Decompose(matrix, out var decScale, out var decRot, out var decPos) ||
            !Space3D.IsFinite(decScale) || !Space3D.IsFinite(decRot) || !Space3D.IsFinite(decPos))
        {
            error = "Transform matrix cannot be decomposed into finite TRS components.";
            return false;
        }
        if (MathF.Abs(decScale.X) <= MinScaleAxis || MathF.Abs(decScale.Y) <= MinScaleAxis || MathF.Abs(decScale.Z) <= MinScaleAxis)
        {
            error = $"Transform matrix has degenerate scale ({decScale.X}, {decScale.Y}, {decScale.Z}).";
            return false;
        }
        float rotLenSq = decRot.LengthSquared();
        if (!float.IsFinite(rotLenSq) || rotLenSq < 1e-12f)
        {
            error = "Decomposed rotation quaternion is degenerate.";
            return false;
        }
        var euler = Space3D.QuaternionToEulerXyz(Quaternion.Normalize(decRot));
        if (!Space3D.IsFinite(euler))
        {
            error = "Extracted Euler angles are non-finite.";
            return false;
        }
        position = decPos;
        rotationRadians = euler;
        scale = decScale;
        return true;
    }

    /// <summary>
    /// Validates reparenting entityId under newParentId (empty/null detaches to root).
    /// Rejects self-references, missing target parents, cycles, and non-invertible parent matrices
    /// when keepWorldPose is true, guaranteeing no NaN is ever produced.
    /// </summary>
    public static bool TryReparent(
        IReadOnlyList<TransformNodeInput> nodes,
        string entityId,
        string newParentId,
        bool keepWorldPose,
        out ReparentResult result)
    {
        result = default;
        if (nodes == null || string.IsNullOrEmpty(entityId))
        {
            result = new(entityId ?? string.Empty, string.Empty, Vector3.Zero, Vector3.Zero, Vector3.One,
                "Entity Id is empty.");
            return false;
        }

        var byId = new Dictionary<string, TransformNodeInput>(nodes.Count, StringComparer.Ordinal);
        foreach (var node in nodes)
        {
            if (!string.IsNullOrEmpty(node.Id) && !byId.ContainsKey(node.Id))
                byId.Add(node.Id, node);
        }

        if (!byId.TryGetValue(entityId, out var target))
        {
            result = new(entityId, string.Empty, Vector3.Zero, Vector3.Zero, Vector3.One,
                $"Entity '{entityId}' does not exist in hierarchy.");
            return false;
        }

        string normalizedParent = NormalizeParentId(newParentId);
        if (string.Equals(normalizedParent, entityId, StringComparison.Ordinal))
        {
            result = new(entityId, normalizedParent, target.Position, target.RotationRadians, target.Scale,
                $"Cannot reparent entity '{entityId}' to itself.");
            return false;
        }

        if (normalizedParent.Length > 0)
        {
            if (!byId.ContainsKey(normalizedParent))
            {
                result = new(entityId, normalizedParent, target.Position, target.RotationRadians, target.Scale,
                    $"Target parent entity '{normalizedParent}' does not exist.");
                return false;
            }

            // Walk upward from newParentId to ensure entityId is not already an ancestor (which would create a cycle).
            var visited = new HashSet<string>(StringComparer.Ordinal);
            string walker = normalizedParent;
            while (walker.Length > 0 && visited.Add(walker))
            {
                if (string.Equals(walker, entityId, StringComparison.Ordinal))
                {
                    result = new(entityId, normalizedParent, target.Position, target.RotationRadians, target.Scale,
                        $"Cannot reparent '{entityId}' under descendant '{normalizedParent}': cycle would be created.");
                    return false;
                }
                walker = byId.TryGetValue(walker, out var parentNode)
                    ? NormalizeParentId(parentNode.ParentId)
                    : string.Empty;
            }
        }

        if (!keepWorldPose)
        {
            result = new(entityId, normalizedParent, target.Position, target.RotationRadians, target.Scale, null);
            return true;
        }

        var solved = Solve(nodes);
        if (!solved.TryGetWorldMatrix(entityId, out var childWorld))
        {
            result = new(entityId, normalizedParent, target.Position, target.RotationRadians, target.Scale,
                $"Failed to resolve current world matrix for entity '{entityId}'.");
            return false;
        }

        Matrix4x4 parentWorld = Matrix4x4.Identity;
        if (normalizedParent.Length > 0 && !solved.TryGetWorldMatrix(normalizedParent, out parentWorld))
        {
            result = new(entityId, normalizedParent, target.Position, target.RotationRadians, target.Scale,
                $"Failed to resolve world matrix for target parent '{normalizedParent}'.");
            return false;
        }

        float det = parentWorld.GetDeterminant();
        if (!float.IsFinite(det) || MathF.Abs(det) <= MinDeterminant || !Matrix4x4.Invert(parentWorld, out var invParent) || !IsFinite(invParent))
        {
            result = new(entityId, normalizedParent, target.Position, target.RotationRadians, target.Scale,
                $"Target parent '{normalizedParent}' has a degenerate non-invertible world matrix (det={det}).");
            return false;
        }

        Matrix4x4 nextLocal = childWorld * invParent;
        if (!TryDecomposeTransform(nextLocal, out var localPos, out var localRot, out var localScale, out var decErr))
        {
            result = new(entityId, normalizedParent, target.Position, target.RotationRadians, target.Scale,
                $"Cannot preserve world pose when reparenting '{entityId}' under '{normalizedParent}': {decErr}");
            return false;
        }

        result = new(entityId, normalizedParent, localPos, localRot, localScale, null);
        return true;
    }
}
