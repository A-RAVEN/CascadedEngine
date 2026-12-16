using System.Numerics;
using System.Runtime.InteropServices;
using Scripting.Managed.Scene;
using static ThreadManagedBench.Program;

namespace ThreadManagedBench;

public static partial class DrawPreparation
{
    private const int VisibilityBlockSize = 1024;
    private const int SmallVisibilityCount = 4097;
    private const int LargeVisibilityCount = 32769;
    private const int AllVisibleCount = 4098;
    private const int AllRejectedCount = 4099;
    private static Instance[]? smallVisibility;
    private static Instance[]? largeVisibility;
    private static Instance[]? allVisible;
    private static Instance[]? allRejected;
    private static Triangle? visibilitySource;

    private readonly record struct Triangle(Vector3 A, Vector3 B, Vector3 C, Vector3 Color);

    [StructLayout(LayoutKind.Sequential)]
    private readonly struct Instance(Vector3 a, Vector3 b, Vector3 c, Vector3 color, uint material)
    {
        internal readonly Vector3 A = a;
        internal readonly Vector3 B = b;
        internal readonly Vector3 C = c;
        internal readonly Vector3 Color = color;
        internal readonly uint Material = material;
    }

    private static unsafe int ExportVisibility(nint destination, int count, int stride, nint output, nint stats)
    {
        GetOwner();
        Check(destination != 0 && output == 0 && stats == 0 && stride == 52 && sizeof(Instance) == stride,
            "Invalid visibility instance destination or layout.");
        Instance[] instances = count switch
        {
            SmallVisibilityCount => SmallVisibility(),
            LargeVisibilityCount => largeVisibility ??= ExpandVisibility(count, 768),
            AllVisibleCount => allVisible ??= RepeatVisibility(count, SmallVisibility()[1]),
            AllRejectedCount => allRejected ??= RepeatVisibility(count, SmallVisibility()[0]),
            _ => throw new ArgumentOutOfRangeException(nameof(count)),
        };
        instances.AsSpan().CopyTo(new Span<Instance>((void*)destination, count));
        return 1;
    }

    private static int PrepareVisibility(nint frame, int count, int mode, nint output, nint stats, bool parallel, bool compact = false)
    {
        Check(frame is >= 0 and < 24, "Visibility frame index is outside the 24-frame plan.");
        Instance[]? instances = count switch
        {
            0 => Array.Empty<Instance>(),
            SmallVisibilityCount => smallVisibility,
            LargeVisibilityCount => largeVisibility,
            AllVisibleCount => allVisible,
            AllRejectedCount => allRejected,
            _ => throw new ArgumentOutOfRangeException(nameof(count)),
        };
        var input = new VisibilityFrame(instances ?? throw new InvalidOperationException("Export visibility instances before preparing a frame."),
            (int)frame, compact);
        return Prepare(count, mode, output, stats, parallel, input);
    }

    private static Instance[] SmallVisibility() => smallVisibility ??= ExpandVisibility(SmallVisibilityCount, 288);

    private static Instance[] RepeatVisibility(int count, Instance instance)
    {
        var repeated = new Instance[count];
        Array.Fill(repeated, instance);
        return repeated;
    }

    private static void ClearVisibility()
    {
        smallVisibility = null;
        largeVisibility = null;
        allVisible = null;
        allRejected = null;
        visibilitySource = null;
    }

    private static Triangle LoadVisibilitySource()
    {
        string path = Environment.GetEnvironmentVariable("CA_VISIBILITY_SCENE") ??
            throw new InvalidOperationException("Set CA_VISIBILITY_SCENE to the Triangle.scene fixture.");
        var source = SceneCodec.Load(path);
        Check(source.Name == "Triangle" && source.Entities.Count == 1, "Expected the Mesh3D Triangle scene.");
        var entity = source.Entities[0];
        var transform = entity.Transform;
        Check(entity.Id == "24cac8a7-301a-4b40-9317-a52120fc5556" && entity.Name == "Triangle" &&
            transform.Position.x == 0 && transform.Position.y == 0 && transform.Position.z == 0 &&
            transform.Rotation.x == 0 && transform.Rotation.y == 0 && transform.Rotation.z == 0 &&
            transform.Scale.x == 1 && transform.Scale.y == 1 && transform.Scale.z == 1,
            "The visibility source must use the original Triangle identity and identity transform.");
        var mesh = entity.MeshRenderer ?? throw new InvalidOperationException("The Triangle scene has no mesh renderer.");
        Check(mesh.ShaderPath == "Shaders/SceneColor" && mesh.MeshPath == null && mesh.GeometryError() == null,
            "Expected a SceneColor inline triangle.");
        var vertices = mesh.Vertices;
        Check(vertices.All(float.IsFinite) && vertices[2] == 0 && vertices[5] == 0 && vertices[8] == 0 &&
            float.IsFinite(mesh.Color.x) && float.IsFinite(mesh.Color.y) && float.IsFinite(mesh.Color.z),
            "The Triangle template must be finite and lie in the XY plane.");
        return new Triangle(new Vector3(vertices[0], vertices[1], vertices[2]),
            new Vector3(vertices[3], vertices[4], vertices[5]), new Vector3(vertices[6], vertices[7], vertices[8]),
            new Vector3(mesh.Color.x, mesh.Color.y, mesh.Color.z));
    }

    private static Instance[] ExpandVisibility(int count, int halfWidth)
    {
        Triangle source = visibilitySource ?? LoadVisibilitySource();
        visibilitySource = source;
        var instances = new Instance[count];
        const float step = 1f / 64f;
        // Place exact contact and outside cases relative to the frustum at frame zero.
        const float cameraX = -12f / 32f, cameraY = -8f / 32f;
        float right = cameraX + 1f - MathF.Min(source.A.X, MathF.Min(source.B.X, source.C.X));
        float left = cameraX - 1f - MathF.Max(source.A.X, MathF.Max(source.B.X, source.C.X));
        float top = cameraY + 1f - MathF.Min(source.A.Y, MathF.Min(source.B.Y, source.C.Y));
        float bottom = cameraY - 1f - MathF.Max(source.A.Y, MathF.Max(source.B.Y, source.C.Y));
        int width = halfWidth * 2 + 1;
        for (int i = 0; i < count; ++i)
        {
            uint index = (uint)i;
            float x = ((int)(Mix(index ^ 0x243f6a88u) % (uint)width) - halfWidth) * step;
            float y = ((int)(Mix(index ^ 0x9e3779b9u) % (uint)width) - halfWidth) * step;
            uint material = Mix(index ^ 0xb7e15162u) & 3;
            int layer = i % 9;
            float z = layer switch { 0 => -.125f, 8 => 1.125f, _ => layer / 8f };
            if (i <= 16 && i != 9)
            {
                material = 1;
                (x, y) = i switch
                {
                    2 => (right - step, 0f), 3 => (right, 0f), 4 => (right + step, 0f),
                    5 => (left + step, 0f), 6 => (left, 0f), 7 => (left - step, 0f),
                    11 => (0f, top - step), 12 => (0f, top), 13 => (0f, top + step),
                    14 => (0f, bottom + step), 15 => (0f, bottom), 16 => (0f, bottom - step),
                    _ => (0f, 0f), // Includes two same-depth layers with different color rotations.
                };
            }

            Vector3 color = ((i + i / 9) % 3) switch
            {
                1 => new Vector3(source.Color.Y, source.Color.Z, source.Color.X),
                2 => new Vector3(source.Color.Z, source.Color.X, source.Color.Y),
                _ => source.Color,
            };
            var center = new Vector3(x, y, z);
            instances[i] = new Instance(source.A + center, source.B + center, source.C + center, color, material);
        }
        return instances;
    }

    private static uint Mix(uint value)
    {
        value = unchecked((value ^ (value >> 16)) * 0x7feb352du);
        value = unchecked((value ^ (value >> 15)) * 0x846ca68bu);
        return value ^ (value >> 16);
    }

    private sealed class VisibilityFrame(Instance[] instances, int frame, bool compact)
    {
        private readonly Vector3 camera = new((frame - 12) / 32f, ((frame * 3) % 17 - 8) / 32f, 0);
        private readonly uint hiddenMaterial = (uint)((frame / 4) % 3);
        internal bool Compact { get; } = compact;

        internal void Fill(Span<Packet> packets, int begin)
        {
            for (int i = 0; i < packets.Length; ++i) packets[i] = Cull(begin + i);
        }

        internal List<Packet> Collect(int begin, int length)
        {
            // Default capacity keeps an all-rejected block free of packet storage.
            var visible = new List<Packet>();
            for (int index = begin; index < begin + length; ++index)
            {
                Packet packet = Cull(index);
                if (packet.Key != uint.MaxValue) visible.Add(packet);
            }
            return visible;
        }

        private unsafe Packet Cull(int index)
        {
            ref readonly Instance instance = ref instances[index];
            if (instance.Material >= 3 || instance.Material == hiddenMaterial) return new Packet { Key = uint.MaxValue };
            Vector3 a = instance.A - camera, b = instance.B - camera, c = instance.C - camera;
            if ((a.X < -1 && b.X < -1 && c.X < -1) || (a.X > 1 && b.X > 1 && c.X > 1) ||
                (a.Y < -1 && b.Y < -1 && c.Y < -1) || (a.Y > 1 && b.Y > 1 && c.Y > 1) ||
                (a.Z < 0 && b.Z < 0 && c.Z < 0) || (a.Z > 1 && b.Z > 1 && c.Z > 1))
                return new Packet { Key = uint.MaxValue };

            Packet packet = default;
            packet.Ordinal = (uint)index;
            packet.Key = (uint)(7 - (int)(a.Z * 8f));
            packet.Positions[0] = a.X; packet.Positions[1] = a.Y; packet.Positions[2] = a.Z;
            packet.Positions[3] = b.X; packet.Positions[4] = b.Y; packet.Positions[5] = b.Z;
            packet.Positions[6] = c.X; packet.Positions[7] = c.Y; packet.Positions[8] = c.Z;
            for (int i = 0; i < 9; i += 3)
            {
                packet.Colors[i] = instance.Color.X;
                packet.Colors[i + 1] = instance.Color.Y;
                packet.Colors[i + 2] = instance.Color.Z;
            }
            return packet;
        }
    }
}
