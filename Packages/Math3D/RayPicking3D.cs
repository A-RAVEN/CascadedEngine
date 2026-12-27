using System;
using System.Collections.Generic;
using System.Numerics;

namespace Cascaded.Math3D;

public readonly record struct Ray3D(Vector3 Origin, Vector3 Direction);

public readonly record struct RayHit3D(string EntityId, float Distance, Vector3 WorldPoint, int TriangleIndex);

public readonly record struct PickableMesh3D(
    string EntityId,
    Matrix4x4 WorldMatrix,
    Bounds3D LocalBounds,
    float[] Vertices,
    int FloatStride,
    uint[] Indices);

/// <summary>
/// Pure CPU viewport ray generation and two-phase mesh picking (world AABB slab broadphase +
/// two-sided Moller-Trumbore triangle narrowphase) built strictly on Space3D conventions.
/// Screen coordinates have top-left origin (0, 0) with +Y downward matching Vulkan &amp; D3D12 viewports.
/// </summary>
public static class RayPicking3D
{
    private const float ParallelEpsilon = 1e-8f;
    private const float TriangleEpsilon = 1e-8f;
    private const float BarycentricTolerance = 1e-6f;
    private const float MinDeterminant = 1e-8f;

    public static Bounds3D ComputeLocalBounds(ReadOnlySpan<float> vertices, int floatStride)
    {
        if (floatStride < 3 || vertices.Length < 3) return Bounds3D.Empty;
        var bounds = Bounds3D.Empty;
        for (int i = 0; i + 2 < vertices.Length; i += floatStride)
        {
            var p = new Vector3(vertices[i], vertices[i + 1], vertices[i + 2]);
            if (Space3D.IsFinite(p))
                bounds = bounds.Encapsulate(p);
        }
        return bounds;
    }

    /// <summary>
    /// Unprojects a viewport pixel coordinate (top-left origin, +Y down) into a world-space ray
    /// spanning from the near clip plane (NDC z=0) to the far clip plane (NDC z=1).
    /// </summary>
    public static bool TryCreateViewportRay(
        float pointerX, float pointerY,
        uint width, uint height,
        Matrix4x4 viewProjection,
        out Ray3D ray,
        out float maxDistance)
    {
        ray = default;
        maxDistance = 0f;
        if (width == 0 || height == 0 ||
            !float.IsFinite(pointerX) || !float.IsFinite(pointerY) ||
            pointerX < 0f || pointerX > width || pointerY < 0f || pointerY > height ||
            !TransformHierarchy3D.IsFinite(viewProjection))
        {
            return false;
        }

        float det = viewProjection.GetDeterminant();
        if (!float.IsFinite(det) || MathF.Abs(det) <= 1e-12f ||
            !Matrix4x4.Invert(viewProjection, out var invVp) ||
            !TransformHierarchy3D.IsFinite(invVp))
        {
            return false;
        }

        float ndcX = 2f * (pointerX / width) - 1f;
        float ndcY = 1f - 2f * (pointerY / height);

        var nearClip = Vector4.Transform(new Vector4(ndcX, ndcY, 0f, 1f), invVp);
        var farClip = Vector4.Transform(new Vector4(ndcX, ndcY, 1f, 1f), invVp);
        if (!float.IsFinite(nearClip.W) || MathF.Abs(nearClip.W) <= 1e-8f ||
            !float.IsFinite(farClip.W) || MathF.Abs(farClip.W) <= 1e-8f)
        {
            return false;
        }

        var nearWorld = new Vector3(nearClip.X / nearClip.W, nearClip.Y / nearClip.W, nearClip.Z / nearClip.W);
        var farWorld = new Vector3(farClip.X / farClip.W, farClip.Y / farClip.W, farClip.Z / farClip.W);
        if (!Space3D.IsFinite(nearWorld) || !Space3D.IsFinite(farWorld))
            return false;

        var delta = farWorld - nearWorld;
        float len = delta.Length();
        if (!float.IsFinite(len) || len <= 1e-6f)
            return false;

        ray = new Ray3D(nearWorld, delta / len);
        maxDistance = len;
        return true;
    }

    public static bool IntersectsBounds(Ray3D ray, Bounds3D bounds, float maxDistance, out float tEnter)
    {
        tEnter = 0f;
        if (!bounds.IsValid || !float.IsFinite(maxDistance) || maxDistance <= 0f)
            return false;

        float tMin = 0f;
        float tMax = maxDistance;

        if (!ClipSlab(ray.Origin.X, ray.Direction.X, bounds.Min.X, bounds.Max.X, ref tMin, ref tMax)) return false;
        if (!ClipSlab(ray.Origin.Y, ray.Direction.Y, bounds.Min.Y, bounds.Max.Y, ref tMin, ref tMax)) return false;
        if (!ClipSlab(ray.Origin.Z, ray.Direction.Z, bounds.Min.Z, bounds.Max.Z, ref tMin, ref tMax)) return false;

        tEnter = tMin;
        return tMax >= tMin;
    }

    private static bool ClipSlab(float origin, float dir, float min, float max, ref float tMin, ref float tMax)
    {
        if (MathF.Abs(dir) < ParallelEpsilon)
            return origin >= min - 1e-6f && origin <= max + 1e-6f;

        float invD = 1f / dir;
        float t0 = (min - origin) * invD;
        float t1 = (max - origin) * invD;
        if (t0 > t1) (t0, t1) = (t1, t0);
        if (t0 > tMin) tMin = t0;
        if (t1 < tMax) tMax = t1;
        return tMax >= tMin;
    }

    /// <summary>
    /// Two-sided Moller-Trumbore ray-triangle intersection (matches non-culled rendering and negative scales).
    /// </summary>
    public static bool IntersectsTriangle(Ray3D ray, Vector3 v0, Vector3 v1, Vector3 v2, out float t)
    {
        t = 0f;
        var e1 = v1 - v0;
        var e2 = v2 - v0;
        var p = Vector3.Cross(ray.Direction, e2);
        float det = Vector3.Dot(e1, p);
        if (!float.IsFinite(det) || MathF.Abs(det) < TriangleEpsilon)
            return false;

        float invDet = 1f / det;
        var tvec = ray.Origin - v0;
        float u = Vector3.Dot(tvec, p) * invDet;
        if (u < -BarycentricTolerance || u > 1f + BarycentricTolerance)
            return false;

        var q = Vector3.Cross(tvec, e1);
        float v = Vector3.Dot(ray.Direction, q) * invDet;
        if (v < -BarycentricTolerance || u + v > 1f + BarycentricTolerance)
            return false;

        float hitT = Vector3.Dot(e2, q) * invDet;
        if (!float.IsFinite(hitT) || hitT < 0f)
            return false;

        t = hitT;
        return true;
    }

    /// <summary>
    /// Tests a single mesh against a world-space ray.
    /// Uses world AABB broadphase followed by narrowphase triangle intersection, always comparing
    /// true world-space distance so non-uniform scale never distorts nearest-hit ordering.
    /// </summary>
    public static bool TryPickMesh(
        Ray3D ray,
        float maxDistance,
        Matrix4x4 worldMatrix,
        Bounds3D localBounds,
        ReadOnlySpan<float> vertices,
        int floatStride,
        ReadOnlySpan<uint> indices,
        out float worldDistance,
        out Vector3 worldHitPoint,
        out int triangleIndex)
    {
        worldDistance = float.PositiveInfinity;
        worldHitPoint = Vector3.Zero;
        triangleIndex = -1;

        if (!TransformHierarchy3D.IsFinite(worldMatrix) || floatStride < 3 || vertices.Length < 3 || indices.Length < 3)
            return false;

        var resolvedLocalBounds = localBounds.IsValid ? localBounds : ComputeLocalBounds(vertices, floatStride);
        if (!resolvedLocalBounds.IsValid) return false;

        var worldBounds = resolvedLocalBounds.Transform(worldMatrix);
        if (!IntersectsBounds(ray, worldBounds, maxDistance, out _))
            return false;

        int vertexCount = vertices.Length / floatStride;
        float det = worldMatrix.GetDeterminant();
        Matrix4x4 invWorld = default;
        bool useLocalRay = float.IsFinite(det) && MathF.Abs(det) > MinDeterminant &&
            Matrix4x4.Invert(worldMatrix, out invWorld) && TransformHierarchy3D.IsFinite(invWorld);

        Ray3D localRay = default;
        if (useLocalRay)
        {
            var lo = Vector3.Transform(ray.Origin, invWorld);
            var ld = Vector3.TransformNormal(ray.Direction, invWorld);
            float ldLen = ld.Length();
            if (Space3D.IsFinite(lo) && Space3D.IsFinite(ld) && ldLen > 1e-7f)
                localRay = new Ray3D(lo, ld / ldLen);
            else
                useLocalRay = false;
        }

        bool hitAny = false;
        float bestDist = maxDistance;
        Vector3 bestPoint = Vector3.Zero;
        int bestTri = -1;

        for (int i = 0; i + 2 < indices.Length; i += 3)
        {
            uint i0 = indices[i], i1 = indices[i + 1], i2 = indices[i + 2];
            if (i0 >= (uint)vertexCount || i1 >= (uint)vertexCount || i2 >= (uint)vertexCount)
                continue;

            int o0 = (int)i0 * floatStride;
            int o1 = (int)i1 * floatStride;
            int o2 = (int)i2 * floatStride;
            var v0 = new Vector3(vertices[o0], vertices[o0 + 1], vertices[o0 + 2]);
            var v1 = new Vector3(vertices[o1], vertices[o1 + 1], vertices[o1 + 2]);
            var v2 = new Vector3(vertices[o2], vertices[o2 + 1], vertices[o2 + 2]);

            if (useLocalRay)
            {
                if (!IntersectsTriangle(localRay, v0, v1, v2, out float tLocal))
                    continue;
                var localPoint = localRay.Origin + localRay.Direction * tLocal;
                var wPoint = Vector3.Transform(localPoint, worldMatrix);
                if (!Space3D.IsFinite(wPoint)) continue;
                float proj = Vector3.Dot(wPoint - ray.Origin, ray.Direction);
                if (proj < 0f || proj > bestDist) continue;
                hitAny = true;
                bestDist = proj;
                bestPoint = wPoint;
                bestTri = i / 3;
            }
            else
            {
                var w0 = Vector3.Transform(v0, worldMatrix);
                var w1 = Vector3.Transform(v1, worldMatrix);
                var w2 = Vector3.Transform(v2, worldMatrix);
                if (!IntersectsTriangle(ray, w0, w1, w2, out float tWorld))
                    continue;
                if (tWorld < 0f || tWorld > bestDist) continue;
                hitAny = true;
                bestDist = tWorld;
                bestPoint = ray.Origin + ray.Direction * tWorld;
                bestTri = i / 3;
            }
        }

        if (!hitAny) return false;
        worldDistance = bestDist;
        worldHitPoint = bestPoint;
        triangleIndex = bestTri;
        return true;
    }

    public static bool PickNearest(
        Ray3D ray,
        float maxDistance,
        IReadOnlyList<PickableMesh3D> candidates,
        out RayHit3D hit)
    {
        hit = default;
        if (candidates == null || candidates.Count == 0 || !float.IsFinite(maxDistance) || maxDistance <= 0f)
            return false;

        bool found = false;
        float bestDistance = maxDistance;
        for (int i = 0; i < candidates.Count; ++i)
        {
            var c = candidates[i];
            if (string.IsNullOrEmpty(c.EntityId) || c.Vertices == null || c.Indices == null)
                continue;
            if (TryPickMesh(ray, bestDistance, c.WorldMatrix, c.LocalBounds, c.Vertices, c.FloatStride, c.Indices,
                out float dist, out var point, out int tri) && dist < bestDistance)
            {
                found = true;
                bestDistance = dist;
                hit = new RayHit3D(c.EntityId, dist, point, tri);
            }
        }
        return found;
    }
}
