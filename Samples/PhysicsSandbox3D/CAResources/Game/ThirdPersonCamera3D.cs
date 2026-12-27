using System;
using System.Numerics;
using Cascaded.Jolt;
using Cascaded.Math3D;

namespace Cascaded.Samples.PhysicsSandbox3D;

/// <summary>
/// Project-side third-person follow camera with Jolt static-layer obstacle pull-in.
/// </summary>
internal sealed class ThirdPersonCamera3D
{
    public Vector3 LookTargetOffset { get; set; } = new(0f, 0.9f, 0f);
    public Vector3 DesiredOffset { get; set; } = new(0f, 3.4f, 6.8f);
    public float CollisionRadius { get; set; } = 0.25f;
    public float FieldOfViewDegrees { get; set; } = 60f;
    public float NearClip { get; set; } = 0.1f;
    public float FarClip { get; set; } = 200f;

    public Vector3 EyePosition { get; private set; } = new(0f, 4.3f, 6.8f);
    public Vector3 LookTarget { get; private set; } = new(0f, 0.9f, 0f);
    private bool initialized;

    public void Reset(Vector3 playerPosition)
    {
        LookTarget = playerPosition + LookTargetOffset;
        EyePosition = LookTarget + DesiredOffset;
        initialized = true;
    }

    public void Update(Vector3 playerPosition, JoltSceneWorld sceneWorld, float dt)
    {
        if (!Space3D.IsFinite(playerPosition)) return;
        var target = playerPosition + LookTargetOffset;
        var desiredEye = target + DesiredOffset;
        var offset = desiredEye - target;

        if (sceneWorld != null && offset.LengthSquared() > 1e-4f &&
            sceneWorld.SweepSphere(target, CollisionRadius, offset, out var hit, PhysicsLayers.Mask(PhysicsLayers.Static)))
        {
            float safeFrac = Math.Clamp(hit.Fraction - 0.05f, 0.15f, 1.0f);
            desiredEye = target + offset * safeFrac;
        }

        if (!initialized || dt <= 0f)
        {
            LookTarget = target;
            EyePosition = desiredEye;
            initialized = true;
            return;
        }

        float alpha = 1f - MathF.Exp(-10f * MathF.Min(dt, 0.1f));
        LookTarget = Vector3.Lerp(LookTarget, target, alpha);
        EyePosition = Vector3.Lerp(EyePosition, desiredEye, alpha);
    }

    public Matrix4x4 ViewProjection(uint width, uint height)
    {
        var view = Matrix4x4.CreateLookAt(EyePosition, LookTarget, Space3D.Up);
        return CameraProjection3D.CreateViewProjection(view, FieldOfViewDegrees, width, height, NearClip, FarClip);
    }
}
