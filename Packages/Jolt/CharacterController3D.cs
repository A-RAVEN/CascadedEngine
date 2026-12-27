using System;
using System.Numerics;
using Cascaded.Math3D;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace Cascaded.Jolt;

[SceneComponent("physics.character")]
public struct CharacterMotor3D
{
    public const string ComponentId = "physics.character";
    public float HalfHeight = 0.5f;
    public float Radius = 0.35f;
    public float MoveSpeed = 5.0f;
    public float JumpHeight = 1.5f;
    public float Gravity = 20.0f;
    public float MaxSlopeDegrees = 45.0f;
    public float PushStrength = 8.0f;
    public float SkinWidth = 0.02f;
    public float GroundSnapDistance = 0.08f;
    public CharacterMotor3D() { }
}

public readonly record struct CharacterInput3D(float MoveRight, float MoveForward, bool JumpPressed)
{
    public static CharacterInput3D FromSnapshot(PlayerInputSnapshot snapshot)
    {
        if (snapshot == null) return default;
        float right = (snapshot.MoveRight.Held ? 1f : 0f) - (snapshot.MoveLeft.Held ? 1f : 0f);
        float forward = (snapshot.MoveForward.Held ? 1f : 0f) - (snapshot.MoveBackward.Held ? 1f : 0f);
        return new CharacterInput3D(right, forward, snapshot.Jump.Pressed);
    }
}

public readonly record struct CharacterState3D(
    Vector3 Position,
    Vector3 Velocity,
    bool IsGrounded,
    Vector3 GroundNormal,
    string GroundEntityId,
    bool OnSteepSlope);

/// <summary>
/// Fixed-step 3D kinematic capsule character controller powered by 3D-12 Jolt capsule sweeps
/// and 3D-11 JoltSceneWorld dynamic body pushing. Writes poses only to the play-copy entity Transform.
/// </summary>
public sealed class CharacterController3D
{
    private const int MaxSlideIterations = 4;

    private readonly JoltSceneWorld sceneWorld;
    private readonly Entity entity;
    private readonly CharacterMotor3D motor;
    private readonly float minWalkableNormalY;
    private readonly uint collisionMask;

    private Vector3 position;
    private Vector3 velocity;
    private bool isGrounded;
    private Vector3 groundNormal = Space3D.Up;
    private string groundEntityId;
    private bool onSteepSlope;

    // Latched input from variable-rate frames until consumed on the next fixed step.
    private float latchedRight;
    private float latchedForward;
    private bool latchedJump;

    public JoltBody Body { get; }
    public Entity Entity => entity;
    public CharacterMotor3D Motor => motor;

    public CharacterState3D State => new(position, velocity, isGrounded, groundNormal, groundEntityId, onSteepSlope);

    private CharacterController3D(JoltSceneWorld sceneWorld, Entity entity, CharacterMotor3D motor, uint collisionMask)
    {
        this.sceneWorld = sceneWorld;
        this.entity = entity;
        this.motor = motor;
        this.collisionMask = collisionMask;
        minWalkableNormalY = MathF.Cos(motor.MaxSlopeDegrees * (MathF.PI / 180f));

        var t = entity.Transform ?? (entity.Transform = Transform.Identity());
        position = Space3D.ValidateFinite(new Vector3(t.Position.x, t.Position.y, t.Position.z), nameof(entity));
        var spec = new BodyCreationSpec(
            PhysicsShapeKind.Capsule,
            position,
            Quaternion.Identity,
            new Vector3(motor.HalfHeight, motor.Radius, 0f),
            BodyMotionType.Kinematic,
            PhysicsLayers.Character,
            AllowSleeping: false);
        Body = sceneWorld.RegisterExternalBody(entity, spec, Vector3.Zero);
    }

    public static CharacterController3D Attach(
        JoltSceneWorld sceneWorld,
        Entity entity,
        CharacterMotor3D? motorOverride = null,
        SceneComponentRegistry registry = null,
        uint? collisionMask = null)
    {
        ArgumentNullException.ThrowIfNull(sceneWorld);
        ArgumentNullException.ThrowIfNull(entity);

        CharacterMotor3D motor;
        if (motorOverride.HasValue)
        {
            motor = motorOverride.Value;
        }
        else
        {
            var reg = registry ?? SceneComponentRegistry.Active;
            if (reg != null && reg.Find(CharacterMotor3D.ComponentId) != null &&
                entity.TryGetComponent<CharacterMotor3D>(out var fromEntity, reg))
                motor = fromEntity;
            else
                motor = new CharacterMotor3D();
        }

        ValidateMotor(motor);
        uint mask = collisionMask ?? (PhysicsLayers.Mask(PhysicsLayers.Static) | PhysicsLayers.Mask(PhysicsLayers.Dynamic));
        return new CharacterController3D(sceneWorld, entity, motor, mask);
    }

    private static void ValidateMotor(CharacterMotor3D m)
    {
        if (!float.IsFinite(m.HalfHeight) || m.HalfHeight < 0f)
            throw new ArgumentOutOfRangeException(nameof(m.HalfHeight), "HalfHeight must be non-negative and finite.");
        if (!float.IsFinite(m.Radius) || m.Radius <= 0f)
            throw new ArgumentOutOfRangeException(nameof(m.Radius), "Radius must be positive and finite.");
        if (!float.IsFinite(m.MoveSpeed) || m.MoveSpeed < 0f)
            throw new ArgumentOutOfRangeException(nameof(m.MoveSpeed), "MoveSpeed must be non-negative and finite.");
        if (!float.IsFinite(m.JumpHeight) || m.JumpHeight < 0f)
            throw new ArgumentOutOfRangeException(nameof(m.JumpHeight), "JumpHeight must be non-negative and finite.");
        if (!float.IsFinite(m.Gravity) || m.Gravity <= 0f)
            throw new ArgumentOutOfRangeException(nameof(m.Gravity), "Gravity must be positive and finite.");
        if (!float.IsFinite(m.MaxSlopeDegrees) || m.MaxSlopeDegrees <= 0f || m.MaxSlopeDegrees > 89f)
            throw new ArgumentOutOfRangeException(nameof(m.MaxSlopeDegrees), "MaxSlopeDegrees must be in (0, 89].");
        if (!float.IsFinite(m.PushStrength) || m.PushStrength < 0f)
            throw new ArgumentOutOfRangeException(nameof(m.PushStrength), "PushStrength must be non-negative and finite.");
        if (!float.IsFinite(m.SkinWidth) || m.SkinWidth <= 0f || m.SkinWidth >= m.Radius * 0.5f)
            throw new ArgumentOutOfRangeException(nameof(m.SkinWidth), "SkinWidth must be positive and less than Radius/2.");
        if (!float.IsFinite(m.GroundSnapDistance) || m.GroundSnapDistance < 0f)
            throw new ArgumentOutOfRangeException(nameof(m.GroundSnapDistance), "GroundSnapDistance must be non-negative and finite.");
    }

    public void LatchInput(PlayerInputSnapshot snapshot) => LatchInput(CharacterInput3D.FromSnapshot(snapshot));

    public void LatchInput(CharacterInput3D input)
    {
        latchedRight = float.IsFinite(input.MoveRight) ? Math.Clamp(input.MoveRight, -1f, 1f) : 0f;
        latchedForward = float.IsFinite(input.MoveForward) ? Math.Clamp(input.MoveForward, -1f, 1f) : 0f;
        latchedJump |= input.JumpPressed;
    }

    public CharacterState3D StepFixed(float dt)
    {
        if (!float.IsFinite(dt) || dt <= 0f)
            throw new ArgumentOutOfRangeException(nameof(dt), dt, "Fixed step dt must be positive and finite.");
        // Throws ObjectDisposedException immediately if JoltSceneWorld was disposed.
        _ = sceneWorld.World;

        // 1. Ground detection via short downward capsule sweep
        float probeDist = motor.SkinWidth + motor.GroundSnapDistance;
        bool wasGrounded = isGrounded;
        Vector3 steepNormal = Vector3.Zero;
        isGrounded = false;
        onSteepSlope = false;
        groundEntityId = null;

        if (velocity.Y <= 0.1f &&
            sceneWorld.SweepCapsule(position, Quaternion.Identity, motor.HalfHeight, motor.Radius,
                new Vector3(0f, -probeDist, 0f), out var groundHit, collisionMask, Body.Id))
        {
            if (groundHit.WorldNormal.Y >= minWalkableNormalY)
            {
                isGrounded = true;
                groundNormal = groundHit.WorldNormal;
                groundEntityId = groundHit.EntityId;
                if (wasGrounded && groundHit.Distance > motor.SkinWidth)
                    position.Y -= (groundHit.Distance - motor.SkinWidth);
                if (velocity.Y < 0f) velocity.Y = 0f;
            }
            else if (groundHit.WorldNormal.Y > 0.05f)
            {
                onSteepSlope = true;
                steepNormal = groundHit.WorldNormal;
            }
        }

        // 2. Consume latched jump (only when grounded; never double-jump in air) & integrate gravity
        bool doJump = latchedJump;
        latchedJump = false;
        if (isGrounded && doJump && motor.JumpHeight > 0f)
        {
            velocity.Y = MathF.Sqrt(2f * motor.Gravity * motor.JumpHeight);
            isGrounded = false;
            groundNormal = Space3D.Up;
            groundEntityId = null;
        }
        if (!isGrounded)
            velocity.Y -= motor.Gravity * dt;

        // 3. Build desired displacement using Space3D axes (+X right, -Z forward)
        var moveDir = Space3D.Right * latchedRight + Space3D.CameraForward * latchedForward;
        float moveLenSq = moveDir.LengthSquared();
        if (moveLenSq > 1f) moveDir /= MathF.Sqrt(moveLenSq);
        var horizVel = moveDir * motor.MoveSpeed;

        Vector3 displacement;
        if (isGrounded)
        {
            // Project horizontal movement onto walkable slope plane so climbing/descending ramps is smooth
            var tangent = horizVel - groundNormal * Vector3.Dot(horizVel, groundNormal);
            float tLen = tangent.Length();
            if (tLen > 1e-6f)
                tangent *= (horizVel.Length() / tLen);
            velocity.X = tangent.X;
            velocity.Z = tangent.Z;
            displacement = tangent * dt;
        }
        else
        {
            velocity.X = horizVel.X;
            velocity.Z = horizVel.Z;
            displacement = velocity * dt;
            if (onSteepSlope)
            {
                // Prevent climbing uphill into a steep slope; slide horizontally/downhill instead
                var horizSteep = new Vector3(steepNormal.X, 0f, steepNormal.Z);
                float hsLen = horizSteep.Length();
                if (hsLen > 1e-5f)
                {
                    horizSteep /= hsLen;
                    float intoSlope = Vector3.Dot(displacement, horizSteep);
                    if (intoSlope < 0f) displacement -= horizSteep * intoSlope;
                }
                if (displacement.Y > 0f && velocity.Y <= 0f) displacement.Y = 0f;
            }
        }

        // 4. Multi-iteration sweep-and-slide with dynamic box pushing
        MoveAndSlide(displacement, dt);

        // 5. Post-move ground snap when walking down gentle ramps
        if (isGrounded && velocity.Y <= 0f)
        {
            if (sceneWorld.SweepCapsule(position, Quaternion.Identity, motor.HalfHeight, motor.Radius,
                new Vector3(0f, -(motor.SkinWidth + motor.GroundSnapDistance), 0f), out var snapHit, collisionMask, Body.Id) &&
                snapHit.WorldNormal.Y >= minWalkableNormalY)
            {
                if (snapHit.Distance > motor.SkinWidth)
                    position.Y -= (snapHit.Distance - motor.SkinWidth);
                groundNormal = snapHit.WorldNormal;
                groundEntityId = snapHit.EntityId;
            }
        }

        // 6. Sync kinematic Jolt body and write back play-copy entity Transform (preserving Scale & Rotation)
        if (!Space3D.IsFinite(position) || !Space3D.IsFinite(velocity))
            throw new InvalidOperationException("CharacterController3D produced non-finite state.");

        Body.SetPose(position, Quaternion.Identity, activate: true);
        var t = entity.Transform ?? (entity.Transform = Transform.Identity());
        t.Position = SceneValues.Vec(position.X, position.Y, position.Z);

        return State;
    }

    private void MoveAndSlide(Vector3 displacement, float dt)
    {
        var rem = displacement;
        for (int iter = 0; iter < MaxSlideIterations; ++iter)
        {
            float remLenSq = rem.LengthSquared();
            if (remLenSq < 1e-10f) break;

            if (!sceneWorld.SweepCapsule(position, Quaternion.Identity, motor.HalfHeight, motor.Radius,
                rem, out var hit, collisionMask, Body.Id))
            {
                position += rem;
                break;
            }

            float remLen = MathF.Sqrt(remLenSq);
            var remDir = rem / remLen;
            float safeDist = MathF.Max(0f, hit.Distance - motor.SkinWidth);
            position += remDir * safeDist;
            if (hit.Fraction == 0f)
                position += hit.WorldNormal * (motor.SkinWidth * 0.5f);

            // Push dynamic rigidbodies when colliding horizontally
            if (motor.PushStrength > 0f &&
                sceneWorld.TryGetBodyMotion(hit.BodyId, out var motion) &&
                motion == BodyMotionType.Dynamic &&
                MathF.Abs(hit.WorldNormal.Y) < 0.5f)
            {
                var pushDir = new Vector3(-hit.WorldNormal.X, 0f, -hit.WorldNormal.Z);
                float pLen = pushDir.Length();
                if (pLen > 1e-5f)
                {
                    pushDir /= pLen;
                    var boxVel = sceneWorld.World.GetLinearVelocity(hit.BodyId);
                    float alongPush = Vector3.Dot(boxVel, pushDir);
                    float maxBoxSpeed = MathF.Max(motor.MoveSpeed * 1.1f, 2f);
                    if (alongPush < maxBoxSpeed)
                    {
                        float impulseMag = motor.PushStrength * dt;
                        sceneWorld.World.AddImpulse(hit.BodyId, pushDir * impulseMag);
                    }
                }
            }

            float usedFraction = Math.Clamp(safeDist / remLen, 0f, 1f);
            var leftover = rem * (1f - usedFraction);

            if (hit.WorldNormal.Y >= minWalkableNormalY)
            {
                // Walkable floor or gentle ramp
                if (velocity.Y < 0f) velocity.Y = 0f;
                isGrounded = true;
                groundNormal = hit.WorldNormal;
                groundEntityId = hit.EntityId;
                float dot = Vector3.Dot(leftover, hit.WorldNormal);
                if (dot < 0f) leftover -= hit.WorldNormal * dot;
                rem = leftover;
            }
            else if (hit.WorldNormal.Y > 0.05f)
            {
                // Steep non-walkable slope: block uphill horizontal climb via flattened wall normal,
                // and project any remaining inward/downward motion & velocity onto the slope plane
                // so the character slides downhill cleanly without repeated fraction==0 nudges or unbounded velocity.Y.
                onSteepSlope = true;
                var wallN = new Vector3(hit.WorldNormal.X, 0f, hit.WorldNormal.Z);
                float wLen = wallN.Length();
                if (wLen > 1e-5f)
                {
                    wallN /= wLen;
                    float intoWall = Vector3.Dot(leftover, wallN);
                    if (intoWall < 0f) leftover -= wallN * intoWall;
                }
                float intoPlane = Vector3.Dot(leftover, hit.WorldNormal);
                if (intoPlane < 0f) leftover -= hit.WorldNormal * intoPlane;
                if (leftover.Y > 0f) leftover.Y = 0f;
                float velIntoPlane = Vector3.Dot(velocity, hit.WorldNormal);
                if (velIntoPlane < 0f)
                {
                    velocity -= hit.WorldNormal * velIntoPlane;
                    if (velocity.Y > 0f) velocity.Y = 0f;
                }
                rem = leftover;
            }
            else
            {
                // Vertical wall or ceiling
                if (hit.WorldNormal.Y < -0.5f && velocity.Y > 0f) velocity.Y = 0f;
                float dot = Vector3.Dot(leftover, hit.WorldNormal);
                if (dot < 0f) leftover -= hit.WorldNormal * dot;
                rem = leftover;
            }
        }
    }
}
