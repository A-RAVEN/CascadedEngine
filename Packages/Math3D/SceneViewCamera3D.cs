using System;
using System.Numerics;
using System.Runtime.InteropServices;

namespace Cascaded.Math3D;

/// <summary>
/// Axis-aligned 3D bounding box used for framing, camera fitting, and broad-phase picking.
/// </summary>
public readonly record struct Bounds3D(Vector3 Min, Vector3 Max)
{
    public static Bounds3D Empty => new(new Vector3(float.PositiveInfinity), new Vector3(float.NegativeInfinity));

    public bool IsValid =>
        Space3D.IsFinite(Min) && Space3D.IsFinite(Max) &&
        Min.X <= Max.X && Min.Y <= Max.Y && Min.Z <= Max.Z;

    public Vector3 Center => (Min + Max) * 0.5f;
    public Vector3 Extents => (Max - Min) * 0.5f;
    public float Radius => MathF.Max(Extents.Length(), 0.1f);

    public Bounds3D Encapsulate(Vector3 point) =>
        new(Vector3.Min(Min, point), Vector3.Max(Max, point));

    public Bounds3D Encapsulate(Bounds3D other) =>
        !other.IsValid ? this : !IsValid ? other : new(Vector3.Min(Min, other.Min), Vector3.Max(Max, other.Max));

    public static Bounds3D FromCenterHalfExtents(Vector3 center, Vector3 halfExtents)
    {
        var h = Vector3.Abs(halfExtents);
        return new(center - h, center + h);
    }

    public Bounds3D Transform(Matrix4x4 matrix)
    {
        if (!IsValid) return Empty;
        var b = Empty;
        for (int i = 0; i < 8; ++i)
        {
            var corner = new Vector3(
                (i & 1) == 0 ? Min.X : Max.X,
                (i & 2) == 0 ? Min.Y : Max.Y,
                (i & 4) == 0 ? Min.Z : Max.Z);
            b = b.Encapsulate(Vector3.Transform(corner, matrix));
        }
        return b;
    }
}

public readonly record struct CameraNavigationInput(
    float RightDragX, float RightDragY,
    float AltLeftDragX, float AltLeftDragY,
    float MiddleDragX, float MiddleDragY,
    float Wheel,
    float MoveRight, float MoveUp, float MoveForward,
    float DeltaSeconds,
    bool RightHeld,
    bool Fast,
    bool Slow,
    bool FrameSelected,
    float SpeedMultiplier = 1f);

/// <summary>
/// Unity-style free SceneView 3D camera controller built strictly on Space3D conventions:
/// - RMB hold + mouse: first-person free look around eye, syncing focus center so orbit/zoom never snaps.
/// - RMB hold + WASD/QE: fly along camera local right/forward and world up; Shift=3x, Ctrl=0.25x.
/// - RMB hold + wheel: exponentially adjust fly speed without zooming distance.
/// - Alt + LMB drag: orbit around focus center at current distance.
/// - MMB drag: pan focus center and eye in camera view plane.
/// - Wheel (non-RMB): dolly zoom along view ray.
/// - F (FrameSelected): frame target bounds while preserving current orientation.
/// </summary>
public sealed class SceneViewCamera3D
{
    public const float DefaultFovDegrees = 60f;
    public const float LookSensitivity = 0.007f;
    public const float MinPitch = -1.55f;
    public const float MaxPitch = 1.55f;
    public const float MinFlySpeed = 0.5f;
    public const float MaxFlySpeed = 200f;
    public const float DefaultFlySpeed = 5f;
    public const float FastMultiplier = 3.0f;
    public const float SlowMultiplier = 0.25f;
    public const float MaxDeltaSeconds = 0.1f;
    private const uint StateMagicV2 = 0x43414D32u; // "CAM2"

    public Vector3 Center { get; private set; }
    public float Yaw { get; private set; }
    public float Pitch { get; private set; }
    public float Distance { get; private set; } = 2f;
    public float Radius { get; private set; } = 1f;
    public float FlySpeed { get; private set; } = DefaultFlySpeed;
    public float FieldOfViewDegrees { get; } = DefaultFovDegrees;

    public Matrix4x4 Orientation => Matrix4x4.CreateRotationX(Pitch) * Matrix4x4.CreateRotationY(Yaw);
    public Vector3 Right => Vector3.TransformNormal(Space3D.Right, Orientation);
    public Vector3 Up => Vector3.TransformNormal(Space3D.Up, Orientation);
    public Vector3 Forward => Vector3.TransformNormal(Space3D.CameraForward, Orientation);
    public Vector3 Eye => Center - Forward * Distance;

    public float NearClip => MathF.Max(0.001f, MathF.Min(Distance, Radius) * 0.001f);
    public float FarClip => MathF.Max(NearClip + 1f, Distance + 100f * MathF.Max(Radius, 1f));

    public Matrix4x4 ViewMatrix()
    {
        var rot = Orientation;
        var eye = Center + Vector3.TransformNormal(Vector3.UnitZ * Distance, rot);
        return Matrix4x4.CreateLookAt(eye, Center, Vector3.TransformNormal(Space3D.Up, rot));
    }

    public Matrix4x4 ViewProjectionMatrix(uint width, uint height) =>
        CameraProjection3D.CreateViewProjection(ViewMatrix(), FieldOfViewDegrees, width, height, NearClip, FarClip);

    public void Frame(Bounds3D bounds, float aspect, bool resetOrientation)
    {
        float safeAspect = (float.IsFinite(aspect) && aspect > 1e-4f) ? aspect : 1f;
        if (resetOrientation)
        {
            Yaw = 0f;
            Pitch = 0f;
        }
        bool empty = !bounds.IsValid;
        Center = empty ? Vector3.Zero : bounds.Center;
        var half = empty ? Vector3.One : bounds.Extents;
        Radius = empty ? 1f : bounds.Radius;
        float halfFovRad = FieldOfViewDegrees * 0.5f * (MathF.PI / 180f);
        Distance = empty
            ? MathF.Sqrt(3f)
            : half.Z + 1.25f * MathF.Max(0.1f, MathF.Max(half.Y, half.X / safeAspect)) / MathF.Tan(halfFovRad);
        if (resetOrientation)
            FlySpeed = Math.Clamp(Radius * 1.5f, MinFlySpeed, MaxFlySpeed);
    }

    public void Navigate(CameraNavigationInput input, uint viewportHeight)
    {
        if (viewportHeight == 0) return;
        float tanHalfFov = MathF.Tan(FieldOfViewDegrees * 0.5f * (MathF.PI / 180f));

        if (input.RightHeld)
        {
            // First-person free look around Eye, then fly, then sync Center = Eye + Forward * Distance.
            var eye = Eye;
            if (float.IsFinite(input.RightDragX) && float.IsFinite(input.RightDragY))
            {
                Yaw -= input.RightDragX * LookSensitivity;
                Pitch = Math.Clamp(Pitch - input.RightDragY * LookSensitivity, MinPitch, MaxPitch);
            }
            if (float.IsFinite(input.Wheel) && input.Wheel != 0f)
            {
                FlySpeed = Math.Clamp(FlySpeed * MathF.Exp(0.15f * input.Wheel), MinFlySpeed, MaxFlySpeed);
            }

            var rot = Orientation;
            var right = Vector3.TransformNormal(Space3D.Right, rot);
            var forward = Vector3.TransformNormal(Space3D.CameraForward, rot);
            float mr = float.IsFinite(input.MoveRight) ? Math.Clamp(input.MoveRight, -1f, 1f) : 0f;
            float mf = float.IsFinite(input.MoveForward) ? Math.Clamp(input.MoveForward, -1f, 1f) : 0f;
            float mu = float.IsFinite(input.MoveUp) ? Math.Clamp(input.MoveUp, -1f, 1f) : 0f;
            var move = right * mr + forward * mf + Space3D.Up * mu;
            float lenSq = move.LengthSquared();
            if (lenSq > 1f) move /= MathF.Sqrt(lenSq);

            float dt = (float.IsFinite(input.DeltaSeconds) && input.DeltaSeconds > 0f)
                ? MathF.Min(input.DeltaSeconds, MaxDeltaSeconds) : 0f;
            float mult = input.Fast ? FastMultiplier : input.Slow ? SlowMultiplier : 1f;
            // Editor preview camera-speed preference multiplies the FINAL translation speed,
            // never the normalized input axis (so >1.0 speeds are not clamped away).
            float speedMult = float.IsFinite(input.SpeedMultiplier)
                ? Math.Clamp(input.SpeedMultiplier, 0.25f, 20f) : 1f;
            eye += move * (FlySpeed * mult * speedMult * dt);

            Center = eye + forward * Distance;
        }
        else
        {
            // Unity Alt + LMB orbit around focus Center
            if (float.IsFinite(input.AltLeftDragX) && float.IsFinite(input.AltLeftDragY) &&
                (input.AltLeftDragX != 0f || input.AltLeftDragY != 0f))
            {
                Yaw -= input.AltLeftDragX * LookSensitivity;
                Pitch = Math.Clamp(Pitch - input.AltLeftDragY * LookSensitivity, MinPitch, MaxPitch);
            }
            // Legacy/synthetic RMB delta without RightHeld also rotates smoothly around Center
            else if (float.IsFinite(input.RightDragX) && float.IsFinite(input.RightDragY) &&
                (input.RightDragX != 0f || input.RightDragY != 0f))
            {
                Yaw -= input.RightDragX * LookSensitivity;
                Pitch = Math.Clamp(Pitch - input.RightDragY * LookSensitivity, MinPitch, MaxPitch);
            }

            // Wheel dolly zoom along view ray
            if (float.IsFinite(input.Wheel) && input.Wheel != 0f)
            {
                Distance = Math.Clamp(Distance * MathF.Exp(-0.15f * input.Wheel), Radius * 0.01f, Radius * 1000f);
            }
        }

        // MMB pan works in both states (moves Center & Eye together in view plane)
        if (float.IsFinite(input.MiddleDragX) && float.IsFinite(input.MiddleDragY) &&
            (input.MiddleDragX != 0f || input.MiddleDragY != 0f))
        {
            float units = 2f * Distance * tanHalfFov / viewportHeight;
            Center += Vector3.TransformNormal(new Vector3(-input.MiddleDragX, input.MiddleDragY, 0f) * units, Orientation);
        }
    }

    public byte[] SaveState(int generation)
    {
        // 40-byte versioned payload: [magic:4][generation:4][center:12][yaw:4][pitch:4][distance:4][radius:4][flySpeed:4]
        byte[] bytes = new byte[40];
        BitConverter.TryWriteBytes(bytes.AsSpan(0, 4), StateMagicV2);
        BitConverter.TryWriteBytes(bytes.AsSpan(4, 4), generation);
        Span<float> values = stackalloc float[8]
        {
            Center.X, Center.Y, Center.Z, Yaw, Pitch, Distance, Radius, FlySpeed
        };
        MemoryMarshal.AsBytes(values).CopyTo(bytes.AsSpan(8));
        return bytes;
    }

    public bool RestoreState(ReadOnlySpan<byte> bytes, out int generation)
    {
        generation = -1;
        if (bytes.Length == 40 && BitConverter.ToUInt32(bytes.Slice(0, 4)) == StateMagicV2)
        {
            var values = MemoryMarshal.Cast<byte, float>(bytes.Slice(8, 32));
            for (int i = 0; i < 8; ++i)
                if (!float.IsFinite(values[i])) return false;
            generation = BitConverter.ToInt32(bytes.Slice(4, 4));
            Center = new Vector3(values[0], values[1], values[2]);
            Yaw = values[3];
            Pitch = Math.Clamp(values[4], MinPitch, MaxPitch);
            Distance = MathF.Max(0.001f, values[5]);
            Radius = MathF.Max(0.1f, values[6]);
            FlySpeed = Math.Clamp(values[7], MinFlySpeed, MaxFlySpeed);
            return true;
        }
        // Backward compatibility with legacy 32-byte payload: [generation:4][7 floats]
        if (bytes.Length == 32)
        {
            var values = MemoryMarshal.Cast<byte, float>(bytes.Slice(4, 28));
            for (int i = 0; i < 7; ++i)
                if (!float.IsFinite(values[i])) return false;
            generation = BitConverter.ToInt32(bytes.Slice(0, 4));
            Center = new Vector3(values[0], values[1], values[2]);
            Yaw = values[3];
            Pitch = Math.Clamp(values[4], MinPitch, MaxPitch);
            Distance = MathF.Max(0.001f, values[5]);
            Radius = MathF.Max(0.1f, values[6]);
            FlySpeed = Math.Clamp(Radius * 1.5f, MinFlySpeed, MaxFlySpeed);
            return true;
        }
        return false;
    }
}
