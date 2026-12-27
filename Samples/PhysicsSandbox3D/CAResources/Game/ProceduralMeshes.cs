using System;
using System.Collections.Generic;
using System.Numerics;
using Cascaded.Math3D;

namespace Cascaded.Samples.PhysicsSandbox3D;

/// <summary>
/// Project-side procedural lit 3D meshes (interleaved float[9]: px,py,pz, nx,ny,nz, r,g,b; stride 36B)
/// sized to match Jolt collider shapes 1:1 without shipping heavy binary model files.
/// </summary>
internal static class ProceduralMeshes
{
    internal const int FloatsPerVertex = 9;
    internal const uint VertexStride = FloatsPerVertex * sizeof(float);

    internal readonly record struct LitMesh(float[] Vertices, uint[] Indices, Bounds3D LocalBounds);

    private static void PushVertex(List<float> verts, Vector3 p, Vector3 n, Vector3 c)
    {
        verts.Add(p.X); verts.Add(p.Y); verts.Add(p.Z);
        verts.Add(n.X); verts.Add(n.Y); verts.Add(n.Z);
        verts.Add(c.X); verts.Add(c.Y); verts.Add(c.Z);
    }

    internal static LitMesh CreateBox(Vector3 halfExtents, Vector3 center, Vector3 color)
    {
        var h = Vector3.Max(Vector3.Abs(halfExtents), new Vector3(0.01f));
        var verts = new List<float>(24 * FloatsPerVertex);
        var inds = new List<uint>(36);

        void Face(Vector3 n, Vector3 u, Vector3 v)
        {
            uint b = (uint)(verts.Count / FloatsPerVertex);
            var fc = center + n * h;
            var du = u * h;
            var dv = v * h;
            PushVertex(verts, fc - du - dv, n, color);
            PushVertex(verts, fc + du - dv, n, color);
            PushVertex(verts, fc + du + dv, n, color);
            PushVertex(verts, fc - du + dv, n, color);
            inds.Add(b + 0); inds.Add(b + 1); inds.Add(b + 2);
            inds.Add(b + 0); inds.Add(b + 2); inds.Add(b + 3);
        }

        Face(Vector3.UnitX, -Vector3.UnitZ, Vector3.UnitY);
        Face(-Vector3.UnitX, Vector3.UnitZ, Vector3.UnitY);
        Face(Vector3.UnitY, Vector3.UnitX, -Vector3.UnitZ);
        Face(-Vector3.UnitY, Vector3.UnitX, Vector3.UnitZ);
        Face(Vector3.UnitZ, Vector3.UnitX, Vector3.UnitY);
        Face(-Vector3.UnitZ, -Vector3.UnitX, Vector3.UnitY);

        var va = verts.ToArray();
        return new LitMesh(va, inds.ToArray(), Bounds3D.FromCenterHalfExtents(center, h));
    }

    internal static LitMesh CreateSphere(float radius, Vector3 center, Vector3 color, int slices = 16, int stacks = 10)
    {
        float r = MathF.Max(0.02f, radius);
        var verts = new List<float>((slices + 1) * (stacks + 1) * FloatsPerVertex);
        var inds = new List<uint>(slices * stacks * 6);

        for (int stack = 0; stack <= stacks; ++stack)
        {
            float phi = MathF.PI * stack / stacks;
            float sinPhi = MathF.Sin(phi);
            float cosPhi = MathF.Cos(phi);
            for (int slice = 0; slice <= slices; ++slice)
            {
                float theta = MathF.Tau * slice / slices;
                var n = new Vector3(sinPhi * MathF.Cos(theta), cosPhi, sinPhi * MathF.Sin(theta));
                PushVertex(verts, center + n * r, n, color);
            }
        }

        int stride = slices + 1;
        for (int stack = 0; stack < stacks; ++stack)
        {
            for (int slice = 0; slice < slices; ++slice)
            {
                uint a = (uint)(stack * stride + slice);
                uint b = (uint)((stack + 1) * stride + slice);
                uint c = (uint)((stack + 1) * stride + slice + 1);
                uint d = (uint)(stack * stride + slice + 1);
                inds.Add(a); inds.Add(d); inds.Add(b);
                inds.Add(d); inds.Add(c); inds.Add(b);
            }
        }

        return new LitMesh(verts.ToArray(), inds.ToArray(), Bounds3D.FromCenterHalfExtents(center, new Vector3(r)));
    }

    internal static LitMesh CreateCapsule(float halfHeight, float radius, Vector3 center, Vector3 color, int slices = 16, int hemiStacks = 6)
    {
        float hh = MathF.Max(0f, halfHeight);
        float r = MathF.Max(0.02f, radius);
        var verts = new List<float>();
        var inds = new List<uint>();

        int totalRings = hemiStacks * 2 + 1;
        for (int ring = 0; ring <= totalRings; ++ring)
        {
            float yOffset;
            float phi;
            if (ring <= hemiStacks)
            {
                yOffset = hh;
                phi = (MathF.PI * 0.5f) * ring / hemiStacks;
            }
            else
            {
                yOffset = -hh;
                phi = MathF.PI * 0.5f + (MathF.PI * 0.5f) * (ring - hemiStacks - 1) / hemiStacks;
            }
            float sinPhi = MathF.Sin(phi);
            float cosPhi = MathF.Cos(phi);
            for (int slice = 0; slice <= slices; ++slice)
            {
                float theta = MathF.Tau * slice / slices;
                var n = new Vector3(sinPhi * MathF.Cos(theta), cosPhi, sinPhi * MathF.Sin(theta));
                var p = center + new Vector3(n.X * r, yOffset + n.Y * r, n.Z * r);
                PushVertex(verts, p, n, color);
            }
        }

        int stride = slices + 1;
        for (int ring = 0; ring < totalRings; ++ring)
        {
            for (int slice = 0; slice < slices; ++slice)
            {
                uint a = (uint)(ring * stride + slice);
                uint b = (uint)((ring + 1) * stride + slice);
                uint c = (uint)((ring + 1) * stride + slice + 1);
                uint d = (uint)(ring * stride + slice + 1);
                inds.Add(a); inds.Add(d); inds.Add(b);
                inds.Add(d); inds.Add(c); inds.Add(b);
            }
        }

        return new LitMesh(verts.ToArray(), inds.ToArray(), Bounds3D.FromCenterHalfExtents(center, new Vector3(r, hh + r, r)));
    }

    /// <summary>Lift 6-float gizmo vertices (pos+color) to 9-float unlit vertices (normal=0).</summary>
    internal static LitMesh LiftUnlitOverlay(float[] verts6, uint[] indices)
    {
        int count = verts6.Length / 6;
        var verts9 = new float[count * FloatsPerVertex];
        for (int i = 0; i < count; ++i)
        {
            int s = i * 6;
            int d = i * FloatsPerVertex;
            verts9[d + 0] = verts6[s + 0];
            verts9[d + 1] = verts6[s + 1];
            verts9[d + 2] = verts6[s + 2];
            verts9[d + 3] = 0f;
            verts9[d + 4] = 0f;
            verts9[d + 5] = 0f;
            verts9[d + 6] = verts6[s + 3];
            verts9[d + 7] = verts6[s + 4];
            verts9[d + 8] = verts6[s + 5];
        }
        return new LitMesh(verts9, indices, Bounds3D.Empty);
    }
}
