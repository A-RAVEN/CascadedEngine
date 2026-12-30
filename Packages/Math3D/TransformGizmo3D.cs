using System;
using System.Collections.Generic;
using System.Numerics;

namespace Cascaded.Math3D;

public enum GizmoMode
{
    Translate = 0,
    Rotate = 1,
    Scale = 2,
}

public enum GizmoAxis
{
    None = 0,
    X = 1,
    Y = 2,
    Z = 3,
}

/// <summary>
/// Pure CPU, zero-GPU, zero-Jolt 3D transform gizmo hit-tester, drag solver, and overlay mesh builder.
/// Lives in optional Packages/Math3D so 2D projects remain completely free of 3D gizmo code.
/// </summary>
public sealed class TransformGizmo3D
{
    public const float ShaftStartFraction = 0.42f;
    public const float ShaftEndFraction = 1.05f;
    public const float HitRadiusFraction = 0.12f;
    public const float RingInnerFraction = 0.80f;
    public const float RingOuterFraction = 1.20f;
    public const float ForeshortenCosThreshold = 0.93f;

    public GizmoMode Mode { get; set; } = GizmoMode.Translate;
    public float TranslateSnap { get; set; }
    public float RotateSnapDegrees { get; set; }
    public float ScaleSnap { get; set; }
    public GizmoAxis HoveredAxis { get; private set; } = GizmoAxis.None;
    public GizmoAxis ActiveAxis { get; private set; } = GizmoAxis.None;
    public bool IsDragging => ActiveAxis != GizmoAxis.None;

    private Vector3 initialPivot;
    private Vector3 initialLocalPos;
    private Vector3 initialLocalRot;
    private Vector3 initialLocalScale;
    private Matrix4x4 initialParentWorld = Matrix4x4.Identity;
    private Matrix4x4 initialParentInverse = Matrix4x4.Identity;
    private bool parentInvertible = true;
    private Quaternion initialParentRot = Quaternion.Identity;
    private Quaternion initialWorldRot = Quaternion.Identity;
    private Vector3 dragAxisWorld;
    private float dragStartParam;
    private Vector3 rotateStartDir;
    private float initialRadius;

    public static float ComputeWorldRadius(Vector3 cameraPosition, Vector3 pivot)
    {
        if (!Space3D.IsFinite(cameraPosition) || !Space3D.IsFinite(pivot)) return 0.5f;
        float dist = Vector3.Distance(cameraPosition, pivot);
        return MathF.Max(0.12f, dist * 0.17f);
    }

    public static Vector3 AxisUnitVector(GizmoAxis axis) => axis switch
    {
        GizmoAxis.X => Vector3.UnitX,
        GizmoAxis.Y => Vector3.UnitY,
        GizmoAxis.Z => Vector3.UnitZ,
        _ => Vector3.Zero,
    };

    public GizmoAxis UpdateHover(Ray3D ray, Vector3 cameraPosition, Vector3 pivot, Matrix4x4? entityWorld = null)
    {
        if (IsDragging) return ActiveAxis;
        HoveredAxis = HitTest(ray, cameraPosition, pivot, entityWorld);
        return HoveredAxis;
    }

    public GizmoAxis HitTest(Ray3D ray, Vector3 cameraPosition, Vector3 pivot, Matrix4x4? entityWorld = null)
    {
        if (!Space3D.IsFinite(ray.Origin) || !Space3D.IsFinite(ray.Direction) ||
            !Space3D.IsFinite(cameraPosition) || !Space3D.IsFinite(pivot))
            return GizmoAxis.None;

        float radius = ComputeWorldRadius(cameraPosition, pivot);
        GizmoAxis bestAxis = GizmoAxis.None;
        float bestRayDepth = float.PositiveInfinity;

        if (Mode == GizmoMode.Rotate)
        {
            foreach (var axis in new[] { GizmoAxis.X, GizmoAxis.Y, GizmoAxis.Z })
            {
                var normal = AxisUnitVector(axis);
                if (!TryIntersectPlane(ray, pivot, normal, out var pt, out float rayT))
                    continue;
                float distFromPivot = Vector3.Distance(pt, pivot);
                if (distFromPivot >= radius * RingInnerFraction &&
                    distFromPivot <= radius * RingOuterFraction &&
                    rayT < bestRayDepth)
                {
                    bestRayDepth = rayT;
                    bestAxis = axis;
                }
            }
            return bestAxis;
        }

        // Translate (world axes) or Scale (entity local axes if provided, else world axes)
        float hitRadius = radius * HitRadiusFraction;
        float startOffset = radius * ShaftStartFraction;
        float endOffset = radius * ShaftEndFraction;
        var viewDir = SafeNormalize(pivot - cameraPosition, -Vector3.UnitZ);
        foreach (var axis in new[] { GizmoAxis.X, GizmoAxis.Y, GizmoAxis.Z })
        {
            var dir = Mode == GizmoMode.Scale && entityWorld.HasValue
                ? SafeNormalize(Vector3.TransformNormal(AxisUnitVector(axis), entityWorld.Value), AxisUnitVector(axis))
                : AxisUnitVector(axis);
            if (MathF.Abs(Vector3.Dot(viewDir, dir)) > ForeshortenCosThreshold)
                continue;
            var segA = pivot + dir * startOffset;
            var segB = pivot + dir * endOffset;
            if (TryRaySegmentDistance(ray, segA, segB, out float dist, out float rayT) &&
                dist <= hitRadius && rayT < bestRayDepth)
            {
                bestRayDepth = rayT;
                bestAxis = axis;
            }
        }
        return bestAxis;
    }

    public bool TryBeginDrag(
        Ray3D ray,
        Vector3 cameraPosition,
        Vector3 pivot,
        Vector3 localPosition,
        Vector3 localRotationRadians,
        Vector3 localScale,
        Matrix4x4 parentWorld,
        out GizmoAxis hitAxis)
    {
        EndDrag();
        var entityWorld = Space3D.CreateModelMatrix(localPosition, localRotationRadians, localScale) * parentWorld;
        hitAxis = HitTest(ray, cameraPosition, pivot, entityWorld);
        if (hitAxis == GizmoAxis.None) return false;

        initialPivot = pivot;
        initialLocalPos = localPosition;
        initialLocalRot = localRotationRadians;
        initialLocalScale = localScale;
        initialParentWorld = parentWorld;
        initialRadius = ComputeWorldRadius(cameraPosition, pivot);

        float det = parentWorld.GetDeterminant();
        parentInvertible = float.IsFinite(det) && MathF.Abs(det) > 1e-8f &&
                           Matrix4x4.Invert(parentWorld, out initialParentInverse) &&
                           TransformHierarchy3D.IsFinite(initialParentInverse);

        initialParentRot = TransformHierarchy3D.TryExtractWorldPose(parentWorld, out var parentPose, out _)
            ? parentPose.Rotation
            : Quaternion.Identity;
        // Space3D uses row-vector convention (World = Local * Parent), where
        // Matrix4x4.CreateFromQuaternion(q2 * q1) == CreateFromQuaternion(q1) * CreateFromQuaternion(q2).
        initialWorldRot = Quaternion.Normalize(initialParentRot * Space3D.EulerXyzToQuaternion(localRotationRadians));

        dragAxisWorld = Mode == GizmoMode.Scale
            ? SafeNormalize(Vector3.TransformNormal(AxisUnitVector(hitAxis), entityWorld), AxisUnitVector(hitAxis))
            : AxisUnitVector(hitAxis);

        if (Mode == GizmoMode.Rotate)
        {
            if (TryIntersectPlane(ray, pivot, dragAxisWorld, out var hitPt, out _))
                rotateStartDir = SafeNormalize(hitPt - pivot, Perpendicular(dragAxisWorld));
            else
                rotateStartDir = Perpendicular(dragAxisWorld);
            dragStartParam = 0f;
        }
        else
        {
            if (!TryClosestPointOnLine(ray, pivot, dragAxisWorld, out dragStartParam))
                return false;
        }

        ActiveAxis = hitAxis;
        HoveredAxis = hitAxis;
        return true;
    }

    public bool UpdateDrag(Ray3D ray, out Vector3 newLocalPosition, out Vector3 newLocalRotationRadians, out Vector3 newLocalScale)
    {
        newLocalPosition = initialLocalPos;
        newLocalRotationRadians = initialLocalRot;
        newLocalScale = initialLocalScale;
        if (!IsDragging || !Space3D.IsFinite(ray.Origin) || !Space3D.IsFinite(ray.Direction))
            return false;

        if (Mode == GizmoMode.Translate)
        {
            if (!TryClosestPointOnLine(ray, initialPivot, dragAxisWorld, out float curT))
                return false;
            float delta = curT - dragStartParam;
            if (!float.IsFinite(delta)) return false;
            if (float.IsFinite(TranslateSnap) && TranslateSnap > 0f)
                delta = MathF.Round(delta / TranslateSnap) * TranslateSnap;
            var worldTarget = initialPivot + dragAxisWorld * delta;
            if (initialParentWorld == Matrix4x4.Identity)
                newLocalPosition = initialLocalPos + dragAxisWorld * delta;
            else if (parentInvertible)
                newLocalPosition = Vector3.Transform(worldTarget, initialParentInverse);
            else
                return false;
            return Space3D.IsFinite(newLocalPosition);
        }

        if (Mode == GizmoMode.Rotate)
        {
            float angle;
            if (TryIntersectPlane(ray, initialPivot, dragAxisWorld, out var hitPt, out _))
            {
                var curDir = SafeNormalize(hitPt - initialPivot, rotateStartDir);
                float sinA = Vector3.Dot(dragAxisWorld, Vector3.Cross(rotateStartDir, curDir));
                float cosA = Math.Clamp(Vector3.Dot(rotateStartDir, curDir), -1f, 1f);
                angle = MathF.Atan2(sinA, cosA);
            }
            else
            {
                // Near-grazing fallback: project ray onto tangent perpendicular to rotateStartDir and axis
                var tangent = SafeNormalize(Vector3.Cross(dragAxisWorld, rotateStartDir), Vector3.UnitY);
                if (!TryClosestPointOnLine(ray, initialPivot, tangent, out float t)) return false;
                angle = t / MathF.Max(initialRadius, 0.1f);
            }
            if (!float.IsFinite(angle)) return false;
            if (float.IsFinite(RotateSnapDegrees) && RotateSnapDegrees > 0f)
            {
                float stepRad = RotateSnapDegrees * (MathF.PI / 180f);
                if (float.IsFinite(stepRad) && stepRad > 0f)
                    angle = MathF.Round(angle / stepRad) * stepRad;
            }
            var deltaQuat = Quaternion.CreateFromAxisAngle(dragAxisWorld, angle);
            var newWorldQuat = Quaternion.Normalize(deltaQuat * initialWorldRot);
            var newLocalQuat = Quaternion.Normalize(Quaternion.Inverse(initialParentRot) * newWorldQuat);
            var tmpPos = initialLocalPos;
            var tmpRot = initialLocalRot;
            Space3D.ApplyRigidPose(new RigidPose3D(tmpPos, newLocalQuat), ref tmpPos, ref tmpRot);
            newLocalRotationRadians = tmpRot;
            return Space3D.IsFinite(newLocalRotationRadians);
        }

        // Scale
        if (!TryClosestPointOnLine(ray, initialPivot, dragAxisWorld, out float curScaleT))
            return false;
        float deltaScale = curScaleT - dragStartParam;
        if (!float.IsFinite(deltaScale)) return false;
        float rawFactor = 1f + deltaScale / MathF.Max(initialRadius, 0.1f);
        if (float.IsFinite(ScaleSnap) && ScaleSnap > 0f)
            rawFactor = 1f + MathF.Round((rawFactor - 1f) / ScaleSnap) * ScaleSnap;
        float factor = MathF.Max(0.05f, rawFactor);
        static float ApplyScaleAxis(float initial, float mult)
        {
            float sign = initial < 0f ? -1f : 1f;
            float mag = MathF.Max(0.01f, MathF.Abs(initial) * mult);
            return sign * mag;
        }
        newLocalScale = ActiveAxis switch
        {
            GizmoAxis.X => new Vector3(ApplyScaleAxis(initialLocalScale.X, factor), initialLocalScale.Y, initialLocalScale.Z),
            GizmoAxis.Y => new Vector3(initialLocalScale.X, ApplyScaleAxis(initialLocalScale.Y, factor), initialLocalScale.Z),
            GizmoAxis.Z => new Vector3(initialLocalScale.X, initialLocalScale.Y, ApplyScaleAxis(initialLocalScale.Z, factor)),
            _ => initialLocalScale,
        };
        return Space3D.IsFinite(newLocalScale);
    }

    public bool CancelDrag(out Vector3 restoredLocalPosition, out Vector3 restoredLocalRotationRadians, out Vector3 restoredLocalScale)
    {
        restoredLocalPosition = initialLocalPos;
        restoredLocalRotationRadians = initialLocalRot;
        restoredLocalScale = initialLocalScale;
        if (!IsDragging) return false;
        ActiveAxis = GizmoAxis.None;
        return true;
    }

    public void ClearHover()
    {
        if (!IsDragging) HoveredAxis = GizmoAxis.None;
    }

    public void EndDrag()
    {
        ActiveAxis = GizmoAxis.None;
    }

    /// <summary>
    /// Build pure CPU colored overlay triangles (interleaved float[6]: px,py,pz,r,g,b)
    /// for project renderers to draw on top of the preview viewport.
    /// </summary>
    public void BuildOverlayMesh(Vector3 cameraPosition, Vector3 pivot, out float[] vertices, out uint[] indices, Matrix4x4? entityWorld = null)
    {
        float r = ComputeWorldRadius(cameraPosition, pivot);
        var verts = new List<float>(1024);
        var inds = new List<uint>(512);

        Vector3 ColorFor(GizmoAxis axis)
        {
            if (axis == ActiveAxis || (!IsDragging && axis == HoveredAxis))
                return new Vector3(1.0f, 0.95f, 0.2f);
            return axis switch
            {
                GizmoAxis.X => new Vector3(0.96f, 0.22f, 0.22f),
                GizmoAxis.Y => new Vector3(0.22f, 0.90f, 0.28f),
                GizmoAxis.Z => new Vector3(0.24f, 0.52f, 1.00f),
                _ => Vector3.One,
            };
        }

        if (Mode == GizmoMode.Rotate)
        {
            float tubeHalf = r * 0.045f;
            const int segments = 32;
            foreach (var axis in new[] { GizmoAxis.X, GizmoAxis.Y, GizmoAxis.Z })
            {
                var n = AxisUnitVector(axis);
                var u = Perpendicular(n);
                var v = Vector3.Cross(n, u);
                var col = ColorFor(axis);
                for (int i = 0; i < segments; ++i)
                {
                    float a0 = (i / (float)segments) * MathF.Tau;
                    float a1 = ((i + 1) / (float)segments) * MathF.Tau;
                    var p0 = pivot + (u * MathF.Cos(a0) + v * MathF.Sin(a0)) * r;
                    var p1 = pivot + (u * MathF.Cos(a1) + v * MathF.Sin(a1)) * r;
                    AddBoxSegment(verts, inds, p0, p1, tubeHalf, col);
                }
            }
        }
        else
        {
            float shaftHalf = r * 0.042f;
            float tipHalf = r * 0.105f;
            float startOff = r * ShaftStartFraction;
            float shaftEnd = r * (Mode == GizmoMode.Translate ? 0.84f : 0.90f);
            float tipEnd = r * ShaftEndFraction;
            var viewDir = SafeNormalize(pivot - cameraPosition, -Vector3.UnitZ);
            foreach (var axis in new[] { GizmoAxis.X, GizmoAxis.Y, GizmoAxis.Z })
            {
                var dir = Mode == GizmoMode.Scale && entityWorld.HasValue
                    ? SafeNormalize(Vector3.TransformNormal(AxisUnitVector(axis), entityWorld.Value), AxisUnitVector(axis))
                    : AxisUnitVector(axis);
                if (MathF.Abs(Vector3.Dot(viewDir, dir)) > ForeshortenCosThreshold)
                    continue;
                var col = ColorFor(axis);
                AddBoxSegment(verts, inds, pivot + dir * startOff, pivot + dir * shaftEnd, shaftHalf, col);
                if (Mode == GizmoMode.Translate)
                    AddPyramidTip(verts, inds, pivot + dir * shaftEnd, pivot + dir * tipEnd, tipHalf, col);
                else
                    AddBoxSegment(verts, inds, pivot + dir * (shaftEnd - tipHalf * 0.4f), pivot + dir * tipEnd, tipHalf * 0.78f, col);
            }
        }

        vertices = verts.ToArray();
        indices = inds.ToArray();
    }

    private static void AddBoxSegment(List<float> verts, List<uint> inds, Vector3 a, Vector3 b, float halfWidth, Vector3 color)
    {
        var diff = b - a;
        float len = diff.Length();
        if (len < 1e-6f) return;
        var dir = diff / len;
        var u = Perpendicular(dir) * halfWidth;
        var v = Vector3.Cross(dir, u);

        uint baseIdx = (uint)(verts.Count / 6);
        void Push(Vector3 p)
        {
            verts.Add(p.X); verts.Add(p.Y); verts.Add(p.Z);
            verts.Add(color.X); verts.Add(color.Y); verts.Add(color.Z);
        }
        Push(a - u - v); Push(a + u - v); Push(a + u + v); Push(a - u + v);
        Push(b - u - v); Push(b + u - v); Push(b + u + v); Push(b - u + v);

        void Quad(uint i0, uint i1, uint i2, uint i3)
        {
            inds.Add(baseIdx + i0); inds.Add(baseIdx + i1); inds.Add(baseIdx + i2);
            inds.Add(baseIdx + i0); inds.Add(baseIdx + i2); inds.Add(baseIdx + i3);
            // Double-sided so culling never hides thin gizmo faces
            inds.Add(baseIdx + i0); inds.Add(baseIdx + i2); inds.Add(baseIdx + i1);
            inds.Add(baseIdx + i0); inds.Add(baseIdx + i3); inds.Add(baseIdx + i2);
        }
        Quad(0, 1, 5, 4);
        Quad(1, 2, 6, 5);
        Quad(2, 3, 7, 6);
        Quad(3, 0, 4, 7);
        Quad(0, 3, 2, 1);
        Quad(4, 5, 6, 7);
    }

    private static void AddPyramidTip(List<float> verts, List<uint> inds, Vector3 baseCenter, Vector3 apex, float halfWidth, Vector3 color)
    {
        var diff = apex - baseCenter;
        float len = diff.Length();
        if (len < 1e-6f) return;
        var dir = diff / len;
        var u = Perpendicular(dir) * halfWidth;
        var v = Vector3.Cross(dir, u);

        uint baseIdx = (uint)(verts.Count / 6);
        void Push(Vector3 p)
        {
            verts.Add(p.X); verts.Add(p.Y); verts.Add(p.Z);
            verts.Add(color.X); verts.Add(color.Y); verts.Add(color.Z);
        }
        Push(baseCenter - u - v);
        Push(baseCenter + u - v);
        Push(baseCenter + u + v);
        Push(baseCenter - u + v);
        Push(apex);

        void Tri(uint i0, uint i1, uint i2)
        {
            inds.Add(baseIdx + i0); inds.Add(baseIdx + i1); inds.Add(baseIdx + i2);
            inds.Add(baseIdx + i0); inds.Add(baseIdx + i2); inds.Add(baseIdx + i1);
        }
        Tri(0, 1, 4); Tri(1, 2, 4); Tri(2, 3, 4); Tri(3, 0, 4);
        Tri(0, 2, 1); Tri(0, 3, 2);
    }

    private static bool TryIntersectPlane(Ray3D ray, Vector3 planePoint, Vector3 planeNormal, out Vector3 hitPoint, out float rayT)
    {
        hitPoint = default;
        rayT = 0f;
        float denom = Vector3.Dot(ray.Direction, planeNormal);
        if (!float.IsFinite(denom) || MathF.Abs(denom) < 0.08f) return false;
        rayT = Vector3.Dot(planePoint - ray.Origin, planeNormal) / denom;
        if (!float.IsFinite(rayT) || rayT <= 0f) return false;
        hitPoint = ray.Origin + ray.Direction * rayT;
        return Space3D.IsFinite(hitPoint);
    }

    private static bool TryClosestPointOnLine(Ray3D ray, Vector3 linePoint, Vector3 lineDirUnit, out float lineParam)
    {
        lineParam = 0f;
        var w0 = linePoint - ray.Origin;
        float b = Vector3.Dot(lineDirUnit, ray.Direction);
        float d = Vector3.Dot(lineDirUnit, w0);
        float e = Vector3.Dot(ray.Direction, w0);
        float denom = 1f - b * b;
        if (!float.IsFinite(denom) || denom < 1e-4f) return false;
        lineParam = (b * e - d) / denom;
        return float.IsFinite(lineParam);
    }

    private static bool TryRaySegmentDistance(Ray3D ray, Vector3 segA, Vector3 segB, out float distance, out float rayT)
    {
        distance = float.PositiveInfinity;
        rayT = float.PositiveInfinity;
        var ab = segB - segA;
        float abLenSq = ab.LengthSquared();
        if (abLenSq < 1e-10f) return false;
        float abLen = MathF.Sqrt(abLenSq);
        var u = ab / abLen;

        if (!TryClosestPointOnLine(ray, segA, u, out float t))
            t = 0f;
        t = Math.Clamp(t, 0f, abLen);
        var segPt = segA + u * t;
        rayT = Vector3.Dot(segPt - ray.Origin, ray.Direction);
        if (!float.IsFinite(rayT) || rayT <= 0f) return false;
        var rayPt = ray.Origin + ray.Direction * rayT;
        distance = Vector3.Distance(segPt, rayPt);
        return float.IsFinite(distance);
    }

    private static Vector3 SafeNormalize(Vector3 v, Vector3 fallback)
    {
        float lenSq = v.LengthSquared();
        return float.IsFinite(lenSq) && lenSq > 1e-10f ? v / MathF.Sqrt(lenSq) : fallback;
    }

    private static Vector3 Perpendicular(Vector3 unit)
    {
        var refAxis = MathF.Abs(unit.Y) < 0.9f ? Vector3.UnitY : Vector3.UnitX;
        return SafeNormalize(Vector3.Cross(unit, refAxis), Vector3.UnitZ);
    }
}
