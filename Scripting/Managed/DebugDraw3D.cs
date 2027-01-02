using System;
using System.Numerics;
using System.Runtime.InteropServices;

namespace Scripting.Managed;

/// <summary>Compact 28-byte vertex consumed by Packages/Rendering DebugLines.slang (POSITION0 + COLOR0).</summary>
[StructLayout(LayoutKind.Sequential, Pack = 4)]
public readonly record struct DebugLineVertex(Vector3 Position, Vector4 Color)
{
    public const int Stride = 28;
}

/// <summary>Per-viewport 3D debug wireframe toggles forwarded from editor UI / preferences to rendering pipelines.</summary>
public readonly record struct DebugDrawOptions(
    bool Enabled,
    bool ShowGrid,
    bool ShowLights,
    bool ShowColliders,
    bool ShowCameras,
    bool ShowSkeletons)
{
    public static DebugDrawOptions PreviewDefault =>
        new(Enabled: true, ShowGrid: true, ShowLights: true, ShowColliders: false, ShowCameras: true, ShowSkeletons: false);

    public static DebugDrawOptions Disabled =>
        new(Enabled: false, ShowGrid: false, ShowLights: false, ShowColliders: false, ShowCameras: false, ShowSkeletons: false);

    public bool AnyCategoryEnabled =>
        Enabled && (ShowGrid || ShowLights || ShowColliders || ShowCameras || ShowSkeletons);
}

/// <summary>
/// Pure-data 3D wireframe collector owned per viewport (ED-12).
/// Zero dependency on Cascaded.Rendering, Cascaded.Animation, Cascaded.Jolt, or Scripting.Editor.
/// Steady-state Clear() resets counts with 0 B GC allocations; bounded per channel to prevent runaway growth.
/// </summary>
public sealed class DebugDraw3D
{
    public const int MaxVerticesPerChannel = 65536;
    private const int InitialCapacity = 512;

    private DebugLineVertex[] depthVertices = new DebugLineVertex[InitialCapacity];
    private DebugLineVertex[] overlayVertices = new DebugLineVertex[InitialCapacity];
    private int depthCount;
    private int overlayCount;

    public int DepthTestedVertexCount => depthCount;
    public int OverlayVertexCount => overlayCount;
    public int TotalVertexCount => depthCount + overlayCount;
    public bool IsEmpty => depthCount == 0 && overlayCount == 0;

    public ReadOnlySpan<DebugLineVertex> DepthTestedVertices => depthVertices.AsSpan(0, depthCount);
    public ReadOnlySpan<DebugLineVertex> OverlayVertices => overlayVertices.AsSpan(0, overlayCount);

    public void Clear()
    {
        depthCount = 0;
        overlayCount = 0;
    }

    private static bool IsFinite(Vector3 v) =>
        float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z);

    private static bool IsFinite(Vector4 v) =>
        float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z) && float.IsFinite(v.W);

    private static bool IsFinite(Quaternion q) =>
        float.IsFinite(q.X) && float.IsFinite(q.Y) && float.IsFinite(q.Z) && float.IsFinite(q.W);

    private static void AppendPair(ref DebugLineVertex[] buffer, ref int count, Vector3 a, Vector3 b, Vector4 color)
    {
        if (count + 2 > MaxVerticesPerChannel) return;
        if (count + 2 > buffer.Length)
        {
            int nextCap = Math.Min(MaxVerticesPerChannel, Math.Max(buffer.Length * 2, count + 2));
            Array.Resize(ref buffer, nextCap);
        }
        buffer[count++] = new DebugLineVertex(a, color);
        buffer[count++] = new DebugLineVertex(b, color);
    }

    public void DrawLine(Vector3 a, Vector3 b, Vector4 color, bool overlay = false)
    {
        if (!IsFinite(a) || !IsFinite(b) || !IsFinite(color)) return;
        if (overlay)
            AppendPair(ref overlayVertices, ref overlayCount, a, b, color);
        else
            AppendPair(ref depthVertices, ref depthCount, a, b, color);
    }

    public void DrawRay(Vector3 origin, Vector3 direction, float length, Vector4 color, bool overlay = false)
    {
        if (!IsFinite(origin) || !IsFinite(direction) || !float.IsFinite(length) || length <= 0f) return;
        float lenSq = direction.LengthSquared();
        if (lenSq < 1e-10f) return;
        Vector3 dir = direction / MathF.Sqrt(lenSq);
        DrawLine(origin, origin + dir * length, color, overlay);
    }

    public void DrawCross(Vector3 center, float size, Vector4 color, bool overlay = false)
    {
        if (!IsFinite(center) || !float.IsFinite(size) || size <= 0f) return;
        float h = size * 0.5f;
        DrawLine(center - new Vector3(h, 0f, 0f), center + new Vector3(h, 0f, 0f), color, overlay);
        DrawLine(center - new Vector3(0f, h, 0f), center + new Vector3(0f, h, 0f), color, overlay);
        DrawLine(center - new Vector3(0f, 0f, h), center + new Vector3(0f, 0f, h), color, overlay);
    }

    public void DrawBox(Vector3 center, Vector3 halfExtents, Quaternion rotation, Vector4 color, bool overlay = false)
    {
        if (!IsFinite(center) || !IsFinite(halfExtents) || !IsFinite(rotation)) return;
        float hx = MathF.Abs(halfExtents.X);
        float hy = MathF.Abs(halfExtents.Y);
        float hz = MathF.Abs(halfExtents.Z);
        Quaternion q = rotation.LengthSquared() > 1e-8f ? Quaternion.Normalize(rotation) : Quaternion.Identity;

        Vector3 Corner(float sx, float sy, float sz) =>
            center + Vector3.Transform(new Vector3(sx * hx, sy * hy, sz * hz), q);

        Vector3 c000 = Corner(-1f, -1f, -1f);
        Vector3 c100 = Corner( 1f, -1f, -1f);
        Vector3 c110 = Corner( 1f,  1f, -1f);
        Vector3 c010 = Corner(-1f,  1f, -1f);
        Vector3 c001 = Corner(-1f, -1f,  1f);
        Vector3 c101 = Corner( 1f, -1f,  1f);
        Vector3 c111 = Corner( 1f,  1f,  1f);
        Vector3 c011 = Corner(-1f,  1f,  1f);

        // Back face
        DrawLine(c000, c100, color, overlay);
        DrawLine(c100, c110, color, overlay);
        DrawLine(c110, c010, color, overlay);
        DrawLine(c010, c000, color, overlay);
        // Front face
        DrawLine(c001, c101, color, overlay);
        DrawLine(c101, c111, color, overlay);
        DrawLine(c111, c011, color, overlay);
        DrawLine(c011, c001, color, overlay);
        // Connecting edges
        DrawLine(c000, c001, color, overlay);
        DrawLine(c100, c101, color, overlay);
        DrawLine(c110, c111, color, overlay);
        DrawLine(c010, c011, color, overlay);
    }

    public void DrawWireSphere(Vector3 center, float radius, Vector4 color, int segments = 16, bool overlay = false)
    {
        if (!IsFinite(center) || !float.IsFinite(radius) || radius <= 0f) return;
        int segs = Math.Clamp(segments, 4, 128);
        DrawCircle(center, Vector3.UnitX, Vector3.UnitY, radius, segs, color, overlay);
        DrawCircle(center, Vector3.UnitX, Vector3.UnitZ, radius, segs, color, overlay);
        DrawCircle(center, Vector3.UnitY, Vector3.UnitZ, radius, segs, color, overlay);
    }

    public void DrawCapsule(
        Vector3 center,
        float radius,
        float halfHeight,
        Quaternion rotation,
        Vector4 color,
        int segments = 12,
        bool overlay = false)
    {
        if (!IsFinite(center) || !float.IsFinite(radius) || !float.IsFinite(halfHeight) || radius <= 0f || halfHeight < 0f || !IsFinite(rotation))
            return;
        int segs = Math.Clamp(segments, 4, 64);
        Quaternion q = rotation.LengthSquared() > 1e-8f ? Quaternion.Normalize(rotation) : Quaternion.Identity;
        Vector3 axisX = Vector3.Transform(Vector3.UnitX, q);
        Vector3 axisY = Vector3.Transform(Vector3.UnitY, q);
        Vector3 axisZ = Vector3.Transform(Vector3.UnitZ, q);

        Vector3 topCenter = center + axisY * halfHeight;
        Vector3 botCenter = center - axisY * halfHeight;

        // Top and bottom cylinder rings
        DrawCircle(topCenter, axisX, axisZ, radius, segs, color, overlay);
        DrawCircle(botCenter, axisX, axisZ, radius, segs, color, overlay);

        // 4 vertical cylinder ribs
        DrawLine(botCenter + axisX * radius, topCenter + axisX * radius, color, overlay);
        DrawLine(botCenter - axisX * radius, topCenter - axisX * radius, color, overlay);
        DrawLine(botCenter + axisZ * radius, topCenter + axisZ * radius, color, overlay);
        DrawLine(botCenter - axisZ * radius, topCenter - axisZ * radius, color, overlay);

        // Top and bottom hemisphere half-arcs in XY and YZ planes
        int halfSegs = Math.Max(2, segs / 2);
        DrawArc(topCenter, axisX, axisY, radius, 0f, MathF.PI, halfSegs, color, overlay);
        DrawArc(topCenter, axisZ, axisY, radius, 0f, MathF.PI, halfSegs, color, overlay);
        DrawArc(botCenter, axisX, -axisY, radius, 0f, MathF.PI, halfSegs, color, overlay);
        DrawArc(botCenter, axisZ, -axisY, radius, 0f, MathF.PI, halfSegs, color, overlay);
    }

    public void DrawCone(
        Vector3 apex,
        Vector3 direction,
        float length,
        float outerAngleRadians,
        Vector4 color,
        int segments = 16,
        bool overlay = false)
    {
        if (!IsFinite(apex) || !IsFinite(direction) || !float.IsFinite(length) || !float.IsFinite(outerAngleRadians))
            return;
        if (length <= 0f || outerAngleRadians <= 1e-4f || outerAngleRadians >= MathF.PI * 0.495f)
            return;
        float lenSq = direction.LengthSquared();
        if (lenSq < 1e-10f) return;

        Vector3 dir = direction / MathF.Sqrt(lenSq);
        BuildOrthonormalBasis(dir, out Vector3 right, out Vector3 up);
        float baseRadius = length * MathF.Tan(outerAngleRadians);
        Vector3 baseCenter = apex + dir * length;
        int segs = Math.Clamp(segments, 4, 128);

        DrawCircle(baseCenter, right, up, baseRadius, segs, color, overlay);
        DrawLine(apex, baseCenter + right * baseRadius, color, overlay);
        DrawLine(apex, baseCenter - right * baseRadius, color, overlay);
        DrawLine(apex, baseCenter + up * baseRadius, color, overlay);
        DrawLine(apex, baseCenter - up * baseRadius, color, overlay);
    }

    public void DrawFrustum(Matrix4x4 invViewProj, Vector4 color, bool overlay = false)
    {
        static bool TryUnproject(Vector3 ndc, Matrix4x4 inv, out Vector3 world)
        {
            Vector4 clip = Vector4.Transform(new Vector4(ndc, 1f), inv);
            if (!float.IsFinite(clip.W) || MathF.Abs(clip.W) < 1e-6f)
            {
                world = default;
                return false;
            }
            world = new Vector3(clip.X / clip.W, clip.Y / clip.W, clip.Z / clip.W);
            return IsFinite(world);
        }

        // Standard Vulkan / D3D12 [0, 1] NDC depth convention.
        if (!TryUnproject(new Vector3(-1f, -1f, 0f), invViewProj, out Vector3 n00)) return;
        if (!TryUnproject(new Vector3( 1f, -1f, 0f), invViewProj, out Vector3 n10)) return;
        if (!TryUnproject(new Vector3( 1f,  1f, 0f), invViewProj, out Vector3 n11)) return;
        if (!TryUnproject(new Vector3(-1f,  1f, 0f), invViewProj, out Vector3 n01)) return;
        if (!TryUnproject(new Vector3(-1f, -1f, 1f), invViewProj, out Vector3 f00)) return;
        if (!TryUnproject(new Vector3( 1f, -1f, 1f), invViewProj, out Vector3 f10)) return;
        if (!TryUnproject(new Vector3( 1f,  1f, 1f), invViewProj, out Vector3 f11)) return;
        if (!TryUnproject(new Vector3(-1f,  1f, 1f), invViewProj, out Vector3 f01)) return;

        // Near plane
        DrawLine(n00, n10, color, overlay);
        DrawLine(n10, n11, color, overlay);
        DrawLine(n11, n01, color, overlay);
        DrawLine(n01, n00, color, overlay);
        // Far plane
        DrawLine(f00, f10, color, overlay);
        DrawLine(f10, f11, color, overlay);
        DrawLine(f11, f01, color, overlay);
        DrawLine(f01, f00, color, overlay);
        // Connecting edges
        DrawLine(n00, f00, color, overlay);
        DrawLine(n10, f10, color, overlay);
        DrawLine(n11, f11, color, overlay);
        DrawLine(n01, f01, color, overlay);
    }

    public void DrawGrid(
        Vector3 center,
        int halfCount,
        float cellSize,
        int majorEvery,
        Vector4 minorColor,
        Vector4 majorColor,
        bool overlay = false)
    {
        if (!IsFinite(center) || !float.IsFinite(cellSize) || cellSize <= 0f || halfCount <= 0) return;
        int n = Math.Clamp(halfCount, 1, 256);
        int major = Math.Max(1, majorEvery);
        float extent = n * cellSize;
        float y = center.Y;

        for (int i = -n; i <= n; ++i)
        {
            float offset = i * cellSize;
            Vector4 c = (i % major == 0) ? majorColor : minorColor;
            // Line parallel to Z
            DrawLine(new Vector3(center.X + offset, y, center.Z - extent), new Vector3(center.X + offset, y, center.Z + extent), c, overlay);
            // Line parallel to X
            DrawLine(new Vector3(center.X - extent, y, center.Z + offset), new Vector3(center.X + extent, y, center.Z + offset), c, overlay);
        }
    }

    private void DrawCircle(Vector3 center, Vector3 axisA, Vector3 axisB, float radius, int segments, Vector4 color, bool overlay)
    {
        float step = MathF.PI * 2f / segments;
        Vector3 prev = center + axisA * radius;
        for (int i = 1; i <= segments; ++i)
        {
            float angle = i * step;
            Vector3 next = center + (axisA * MathF.Cos(angle) + axisB * MathF.Sin(angle)) * radius;
            DrawLine(prev, next, color, overlay);
            prev = next;
        }
    }

    private void DrawArc(
        Vector3 center, Vector3 axisA, Vector3 axisB, float radius,
        float startAngle, float endAngle, int segments, Vector4 color, bool overlay)
    {
        float step = (endAngle - startAngle) / segments;
        Vector3 prev = center + (axisA * MathF.Cos(startAngle) + axisB * MathF.Sin(startAngle)) * radius;
        for (int i = 1; i <= segments; ++i)
        {
            float angle = startAngle + i * step;
            Vector3 next = center + (axisA * MathF.Cos(angle) + axisB * MathF.Sin(angle)) * radius;
            DrawLine(prev, next, color, overlay);
            prev = next;
        }
    }

    private static void BuildOrthonormalBasis(Vector3 normal, out Vector3 tangent, out Vector3 bitangent)
    {
        Vector3 refVec = MathF.Abs(normal.Y) < 0.99f ? Vector3.UnitY : Vector3.UnitX;
        tangent = Vector3.Normalize(Vector3.Cross(refVec, normal));
        bitangent = Vector3.Cross(normal, tangent);
    }
}
