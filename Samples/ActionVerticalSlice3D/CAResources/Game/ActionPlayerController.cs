using System;
using System.Globalization;
using System.Numerics;
using Cascaded.Animation;
using Cascaded.Jolt;
using Cascaded.Rendering;
using Scripting.Managed;
using Scripting.Managed.Input;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.ActionVerticalSlice3D;

/// <summary>Immutable per-frame gameplay/telemetry snapshot shared between the behavior and the renderer/HUD.</summary>
internal sealed class ActionSliceSnapshot
{
    public bool Active;
    public string State = "Idle";
    public string Montage = string.Empty;
    public float MontageWeight;
    public int ActiveHitboxes;
    public int ActiveNotifyStates;
    public bool Paused;
    public Vector3 Position;
    public float Speed;
    public bool Grounded = true;
    public float GroundNormalY = 1f;
    public float SlopeDegrees;
    public bool IkApplied;
    public float IkError;
    public int Footsteps;
    public int AttackSfx;
    public int DodgeSfx;
    public int HitboxBegins;
    public int HitboxEnds;
    public int DodgeBegins;
    public int DodgeEnds;
    public int Interrupts;
    public int StateChanges;
    public int StateTransitions;
    public string LastFromState = string.Empty;
    public string LastToState = string.Empty;
    public bool InertializerActive;
    public float Stamina = 100f;
    public int Combo;
    public int PauseToggles;
    public int JumpCount;
    public bool Dodging;
    public bool AttackStarted;
    public bool DodgeStarted;
    public string Error = string.Empty;
}

/// <summary>Process-wide hand-off between the player controller behavior, renderer, HUD and telemetry writer.</summary>
internal static class ActionSliceGameState
{
    private static readonly object Gate = new();
    private static ActionSliceSnapshot snapshot = new();
    private static bool active;
    private static bool skinValid;
    private static Matrix4x4 heroModel = Matrix4x4.Identity;
    private static readonly Matrix4x4[] renderSkin = new Matrix4x4[ActionSliceSkeleton.JointCount];
    private static readonly Matrix4x4[] renderBoneWorlds = new Matrix4x4[ActionSliceSkeleton.JointCount];
    private static bool boneWorldsValid;
    private static bool ikDebugValid;
    private static Vector3 ikLeftWorld;
    private static Vector3 ikRightWorld;
    private static Vector3 capsuleCenter;
    private static float capsuleRadius = 0.35f;
    private static float capsuleHalfHeight = 0.55f;
    private static bool capsuleValid;
    private static bool cameraValid;
    private static Vector3 cameraPos = new(0f, 3.05f, 10.3f);
    private static Vector3 cameraTarget = new(0f, 1.3f, 5.5f);

    public static void SetActive(bool value)
    {
        lock (Gate)
        {
            active = value;
            if (!value) skinValid = false;
        }
    }

    public static void PublishSnapshot(ActionSliceSnapshot value)
    {
        lock (Gate) snapshot = value;
    }

    public static ActionSliceSnapshot CaptureSnapshot()
    {
        lock (Gate) return snapshot;
    }

    public static void PublishSkin(
        Matrix4x4 model,
        ReadOnlySpan<Matrix4x4> skin,
        ReadOnlySpan<Matrix4x4> boneWorlds = default,
        bool ikValid = false,
        Vector3 leftIkWorld = default,
        Vector3 rightIkWorld = default,
        bool hasCapsule = false,
        Vector3 capCenter = default,
        float capRadius = 0.35f,
        float capHalfHeight = 0.55f)
    {
        lock (Gate)
        {
            heroModel = model;
            int n = Math.Min(skin.Length, renderSkin.Length);
            for (int i = 0; i < n; ++i) renderSkin[i] = skin[i];
            for (int i = n; i < renderSkin.Length; ++i) renderSkin[i] = Matrix4x4.Identity;
            skinValid = n > 0;

            if (boneWorlds.Length >= renderBoneWorlds.Length)
            {
                for (int i = 0; i < renderBoneWorlds.Length; ++i) renderBoneWorlds[i] = boneWorlds[i];
                boneWorldsValid = true;
            }
            else
            {
                boneWorldsValid = false;
            }

            ikDebugValid = ikValid;
            ikLeftWorld = leftIkWorld;
            ikRightWorld = rightIkWorld;
            capsuleValid = hasCapsule;
            capsuleCenter = capCenter;
            capsuleRadius = capRadius;
            capsuleHalfHeight = capHalfHeight;
        }
    }

    public static bool CopyDebugOverlay(
        Matrix4x4[] destBoneWorlds,
        out Matrix4x4 model,
        out bool ikValid,
        out Vector3 leftIk,
        out Vector3 rightIk,
        out bool hasCapsule,
        out Vector3 capCenter,
        out float capRadius,
        out float capHalfHeight)
    {
        lock (Gate)
        {
            model = heroModel;
            ikValid = active && ikDebugValid;
            leftIk = ikLeftWorld;
            rightIk = ikRightWorld;
            hasCapsule = active && capsuleValid;
            capCenter = capsuleCenter;
            capRadius = capsuleRadius;
            capHalfHeight = capsuleHalfHeight;
            if (!active || !boneWorldsValid || destBoneWorlds == null || destBoneWorlds.Length < renderBoneWorlds.Length)
                return false;
            for (int i = 0; i < renderBoneWorlds.Length; ++i) destBoneWorlds[i] = renderBoneWorlds[i];
            return true;
        }
    }

    public static bool CopySkin(Matrix4x4[] destination, out Matrix4x4 model)
    {
        lock (Gate)
        {
            model = heroModel;
            if (!active || !skinValid || destination == null) return false;
            int n = Math.Min(destination.Length, renderSkin.Length);
            for (int i = 0; i < n; ++i) destination[i] = renderSkin[i];
            return n == ActionSliceSkeleton.JointCount;
        }
    }

    public static void PublishCamera(Vector3 position, Vector3 target)
    {
        lock (Gate)
        {
            cameraPos = position;
            cameraTarget = target;
            cameraValid = true;
        }
    }

    public static bool TryGetCamera(out ForwardPbrCamera camera)
    {
        lock (Gate)
        {
            camera = new ForwardPbrCamera(cameraPos, cameraTarget, Vector3.UnitY, 55f, 0.1f, 200f);
            return cameraValid;
        }
    }

    public static void Reset()
    {
        lock (Gate)
        {
            active = false;
            skinValid = false;
            boneWorldsValid = false;
            ikDebugValid = false;
            capsuleValid = false;
            snapshot = new ActionSliceSnapshot();
            cameraValid = false;
            cameraPos = new Vector3(0f, 3.05f, 10.3f);
            cameraTarget = new Vector3(0f, 1.3f, 5.5f);
        }
    }
}

/// <summary>
/// Fixed-step third-person action character controller: Jolt capsule sweeps driven by the CharacterMotor3D
/// scene component (walk / sprint / jump / 20° ramp traversal / pillar collision / dodge dash), Jolt downward
/// foot raycasts for slope IK targets, third-person follow camera, animation driver and telemetry.
/// </summary>
[EntityScript("action.player", DisplayName = "Action Player Controller")]
public sealed class ActionPlayerController : EntityBehavior
{
    private const float RunSpeedMultiplier = 1.75f;
    private const float DodgeDashSpeedMultiplier = 2.4f;
    private const float DodgeDurationSeconds = 0.34f;
    private const float SlopeIkThresholdNormalY = 0.985f;
    private const float SlopeIkRootDrop = 0.10f;

    private ActionAnimAssets assets;
    private ActionAnimDriver driver;
    private CharacterMotor3D motor;
    private SceneComponentRegistry registry;
    private ActionSliceProject project;
    private string initError = string.Empty;

    private Vector3 position;
    private Vector3 velocity;
    private bool grounded;
    private Vector3 groundNormal = Vector3.UnitY;
    private float yaw;
    private float targetYaw;

    private float latchedRight;
    private float latchedForward;
    private bool latchedSprint;
    private bool latchedJump;

    private float dodgeTimer;
    private Vector3 dodgeDir = new(0f, 0f, -1f);
    private float stamina = 100f;
    private int combo;
    private float comboTimer;
    private int jumpCount;
    private int pauseTogglesSeen;
    private bool attackStarted;
    private bool dodgeStarted;
    private bool attackInterrupted;

    private float ikTargetLeftY;
    private float ikTargetRightY;
    private bool ikEnabled;
    private bool ikTargetsValid;

    private ActionAnimState lastState;
    private int stateChanges;
    private bool skillReady;
    private int cachedActionRevision = -1;
    private InputActionId moveActionId = InputActionId.Invalid;
    private InputActionId jumpActionId = InputActionId.Invalid;
    private InputActionId sprintActionId = InputActionId.Invalid;
    private InputActionId attackActionId = InputActionId.Invalid;
    private InputActionId dodgeActionId = InputActionId.Invalid;
    private Vector3 camPos = new(0f, 3.05f, 10.3f);
    private Vector3 camTarget = new(0f, 1.3f, 5.5f);
    private float horizSpeed;
    private Matrix4x4 lastModel = Matrix4x4.Identity;

    public override void OnStart()
    {
        project = ActionSliceProject.Current;
        registry = SceneComponentRegistry.Active;
        try
        {
            if (!TryGetComponent(out motor))
                motor = new CharacterMotor3D();
            if (Transform == null || Entity.Transform == null)
                throw new InvalidOperationException("Hero entity has no transform.");
            position = new Vector3(Entity.Transform.Position.x, Entity.Transform.Position.y, Entity.Transform.Position.z);
            yaw = 0f;
            targetYaw = 0f;
            camPos = position + new Vector3(0f, 2.2f, 4.8f);
            camTarget = position + new Vector3(0f, 0.45f, 0f);

            assets = ActionAnimAssets.Load(Scene, Entity, registry);
            driver = new ActionAnimDriver(EntityId, assets);
            driver.OnFootstep = _ => project?.PlayCue("Audio/Footstep.cue", position, 0.8f);
            driver.OnSwingSfx = () => project?.PlayCue("Audio/AttackSwing.cue", position, 1.0f);
            driver.OnDodgeSfx = () => project?.PlayCue("Audio/Dodge.cue", position, 0.9f);
            lastState = driver.CurrentState;
            grounded = false;
            velocity = Vector3.Zero;
            skillReady = true;
            Publish();
            if (!string.IsNullOrEmpty(assets.UsedFallback))
                Console.Error.WriteLine($"[ActionVerticalSlice3D] Animation asset fallback in use: {assets.UsedFallback}");
        }
        catch (Exception ex)
        {
            initError = ex.GetBaseException().Message;
            Console.Error.WriteLine($"[ActionVerticalSlice3D][ActionPlayerController] init failed: {ex}");
            Publish();
        }
    }

    public override void OnFixedUpdate(double fixedDeltaSeconds)
    {
        if (!skillReady || initError.Length > 0) return;
        if (project == null || project.Paused) return;
        var world = project.PlayWorld;
        if (world == null) return;

        float dt = (float)fixedDeltaSeconds;
        if (!(dt > 0f) || !float.IsFinite(dt)) return;

        float halfHeight = motor.HalfHeight;
        float radius = motor.Radius;
        float skin = motor.SkinWidth;
        float snap = motor.GroundSnapDistance;
        float gravity = motor.Gravity;
        uint mask = PhysicsLayers.Mask(PhysicsLayers.Static) | PhysicsLayers.Mask(PhysicsLayers.Dynamic);
        float minWalkableY = MathF.Cos(motor.MaxSlopeDegrees * (MathF.PI / 180f));

        if (dodgeTimer > 0f) dodgeTimer = MathF.Max(0f, dodgeTimer - dt);
        bool dodging = dodgeTimer > 0f;

        // 1. Ground detection via short downward capsule sweep (same contract as CharacterController3D).
        float probeDist = skin + snap;
        bool wasGrounded = grounded;
        grounded = false;
        groundNormal = Vector3.UnitY;
        if (velocity.Y <= 0.1f &&
            world.SweepCapsule(position, Quaternion.Identity, halfHeight, radius,
                new Vector3(0f, -probeDist, 0f), out var groundHit, mask))
        {
            if (groundHit.WorldNormal.Y >= minWalkableY)
            {
                grounded = true;
                groundNormal = groundHit.WorldNormal;
                if (wasGrounded && groundHit.Distance > skin)
                    position.Y -= (groundHit.Distance - skin);
                if (velocity.Y < 0f) velocity.Y = 0f;
            }
        }

        // 2. Jump & gravity.
        bool doJump = latchedJump;
        latchedJump = false;
        if (grounded && doJump && motor.JumpHeight > 0f && !dodging)
        {
            velocity.Y = MathF.Sqrt(2f * gravity * motor.JumpHeight);
            grounded = false;
            groundNormal = Vector3.UnitY;
            jumpCount++;
        }
        if (!grounded) velocity.Y -= gravity * dt;

        // 3. Build horizontal displacement.
        float walkSpeed = MathF.Max(0.1f, motor.MoveSpeed);
        float runSpeed = walkSpeed * RunSpeedMultiplier;
        Vector3 moveInput = new Vector3(latchedRight, 0f, -latchedForward);
        float inputLenSq = moveInput.LengthSquared();
        if (inputLenSq > 1f) moveInput /= MathF.Sqrt(inputLenSq);

        Vector3 moveDir;
        float speed;
        if (dodging)
        {
            moveDir = dodgeDir;
            speed = runSpeed * DodgeDashSpeedMultiplier;
        }
        else
        {
            moveDir = moveInput;
            speed = latchedSprint && stamina > 1f ? runSpeed : walkSpeed;
        }
        Vector3 horizVel = moveDir * speed;

        Vector3 displacement;
        if (grounded)
        {
            Vector3 tangent = horizVel - groundNormal * Vector3.Dot(horizVel, groundNormal);
            float tLen = tangent.Length();
            if (tLen > 1e-6f) tangent *= horizVel.Length() / tLen;
            velocity.X = tangent.X;
            velocity.Z = tangent.Z;
            displacement = tangent * dt;
        }
        else
        {
            velocity.X = horizVel.X;
            velocity.Z = horizVel.Z;
            displacement = velocity * dt;
        }

        // 4. Sweep-and-slide with obstacle blocking.
        MoveAndSlide(world, ref position, displacement, halfHeight, radius, skin, minWalkableY, mask, ref grounded);

        // 5. Post-move ground snap while walking down gentle ramps.
        if (grounded && velocity.Y <= 0f)
        {
            if (world.SweepCapsule(position, Quaternion.Identity, halfHeight, radius,
                    new Vector3(0f, -(skin + snap), 0f), out var snapHit, mask) &&
                snapHit.WorldNormal.Y >= minWalkableY)
            {
                if (snapHit.Distance > skin)
                    position.Y -= (snapHit.Distance - skin);
                groundNormal = snapHit.WorldNormal;
            }
        }

        // 6. Face movement direction & write back to the play-copy transform.
        if (dodging || inputLenSq > 0.01f)
        {
            Vector3 facing = dodging ? dodgeDir : moveInput;
            if (facing.LengthSquared() > 1e-6f)
                targetYaw = MathF.Atan2(-facing.X, -facing.Z);
        }
        float yawDelta = WrapAngle(targetYaw - yaw);
        float maxTurn = 14f * dt;
        yaw = WrapAngle(yaw + Math.Clamp(yawDelta, -maxTurn, maxTurn));

        horizSpeed = MathF.Sqrt(velocity.X * velocity.X + velocity.Z * velocity.Z);
        var t = Entity.Transform;
        t.Position = SceneValues.Vec(position.X, position.Y, position.Z);
        t.Rotation = SceneValues.Vec(0f, yaw, 0f);
        lastModel = Matrix4x4.CreateRotationY(yaw) * Matrix4x4.CreateTranslation(position);

        // 7. Foot raycasts on walkable slopes -> model-space TwoBoneIK targets.
        ikEnabled = false;
        ikTargetsValid = false;
        float slopeNormalY = grounded ? groundNormal.Y : 1f;
        if (grounded && slopeNormalY < SlopeIkThresholdNormalY && slopeNormalY > 0.2f)
        {
            Vector3 leftFoot = position + RotateY(new Vector3(-0.14f, 0f, 0f), yaw);
            Vector3 rightFoot = position + RotateY(new Vector3(0.14f, 0f, 0f), yaw);
            float rayMax = halfHeight + radius + 1.5f;
            bool leftHit = world.Raycast(leftFoot + new Vector3(0f, 0.6f, 0f), new Vector3(0f, -1f, 0f), rayMax, out var lh, mask);
            bool rightHit = world.Raycast(rightFoot + new Vector3(0f, 0.6f, 0f), new Vector3(0f, -1f, 0f), rayMax, out var rh, mask);
            if (leftHit && rightHit)
            {
                ikTargetLeftY = (lh.WorldPoint.Y + ActionSliceAnimContract.AnkleHeight) - position.Y;
                ikTargetRightY = (rh.WorldPoint.Y + ActionSliceAnimContract.AnkleHeight) - position.Y;
                ikEnabled = true;
                ikTargetsValid = true;
            }
        }

        // 8. Stamina drain while sprinting.
        if (latchedSprint && !dodging && horizSpeed > walkSpeed * 1.05f)
            stamina = MathF.Max(0f, stamina - 12f * dt);
        else
            stamina = MathF.Min(100f, stamina + 8f * dt);
    }

    private static void MoveAndSlide(
        JoltSceneWorld world, ref Vector3 pos, Vector3 displacement, float halfHeight, float radius, float skin,
        float minWalkableY, uint mask, ref bool grounded)
    {
        Vector3 rem = displacement;
        for (int iter = 0; iter < 4; ++iter)
        {
            float remLenSq = rem.LengthSquared();
            if (remLenSq < 1e-10f) break;
            if (!world.SweepCapsule(pos, Quaternion.Identity, halfHeight, radius, rem, out var hit, mask))
            {
                pos += rem;
                break;
            }
            float remLen = MathF.Sqrt(remLenSq);
            Vector3 remDir = rem / remLen;
            float safeDist = MathF.Max(0f, hit.Distance - skin);
            pos += remDir * safeDist;
            if (hit.Fraction == 0f)
                pos += hit.WorldNormal * (skin * 0.5f);
            float usedFraction = Math.Clamp(safeDist / remLen, 0f, 1f);
            Vector3 leftover = rem * (1f - usedFraction);
            if (hit.WorldNormal.Y >= minWalkableY)
                grounded = true;
            float dot = Vector3.Dot(leftover, hit.WorldNormal);
            if (dot < 0f) leftover -= hit.WorldNormal * dot;
            rem = leftover;
        }
    }

    private static float WrapAngle(float angle)
    {
        if (!float.IsFinite(angle)) return 0f;
        while (angle > MathF.PI) angle -= MathF.PI * 2f;
        while (angle < -MathF.PI) angle += MathF.PI * 2f;
        return angle;
    }

    private static Vector3 RotateY(Vector3 v, float radians)
    {
        float c = MathF.Cos(radians);
        float s = MathF.Sin(radians);
        return new Vector3(v.X * c + v.Z * s, v.Y, -v.X * s + v.Z * c);
    }

    public override void OnUpdate(GameUpdateContext update)
    {
        if (!skillReady || initError.Length > 0 || driver == null)
        {
            Publish();
            return;
        }
        project ??= ActionSliceProject.Current;
        bool paused = project != null && project.Paused;
        if (project != null && project.PauseToggleCount != pauseTogglesSeen)
        {
            pauseTogglesSeen = project.PauseToggleCount;
        }

        var actions = update.Actions;
        if (actions != null && actions.Count > 0)
        {
            if (actions.Revision != cachedActionRevision)
            {
                cachedActionRevision = actions.Revision;
                actions.TryGetId(ActionSliceInputMap.Move, out moveActionId);
                actions.TryGetId(ActionSliceInputMap.Jump, out jumpActionId);
                actions.TryGetId(ActionSliceInputMap.Sprint, out sprintActionId);
                actions.TryGetId(ActionSliceInputMap.Attack, out attackActionId);
                actions.TryGetId(ActionSliceInputMap.Dodge, out dodgeActionId);
            }

            Vector2 move2D = actions.Get(moveActionId).Axis2D;
            latchedForward = move2D.Y;
            latchedRight = move2D.X;
            latchedSprint = actions.Get(sprintActionId).Button.Held;
            if (actions.Get(jumpActionId).Button.Pressed) latchedJump = true;

            if (!paused)
            {
                bool dodgePressed = actions.Get(dodgeActionId).Button.Pressed;
                bool attackPressed = actions.Get(attackActionId).Button.Pressed;
                if (dodgePressed && dodgeTimer <= 0f)
                {
                    Vector3 moveInput = new Vector3(latchedRight, 0f, -latchedForward);
                    if (moveInput.LengthSquared() < 1e-4f)
                        moveInput = RotateY(new Vector3(0f, 0f, -1f), yaw);
                    dodgeDir = Vector3.Normalize(moveInput);
                    dodgeTimer = DodgeDurationSeconds;
                    dodgeStarted = driver.PlayDodge();
                }
                else if (attackPressed && dodgeTimer <= 0f)
                {
                    bool wasAttack = driver.AttackMontageActive;
                    if (driver.PlayAttack())
                    {
                        attackStarted = true;
                        if (!wasAttack)
                        {
                            combo++;
                            comboTimer = 2.0f;
                        }
                    }
                }
            }
        }

        if (comboTimer > 0f) comboTimer = MathF.Max(0f, comboTimer - (float)update.DeltaSeconds);
        if (comboTimer <= 0f && combo > 0 && driver.ActiveMontageName.Length == 0) combo = 0;

        float dt = (float)Math.Clamp(update.DeltaSeconds, 0.0, 0.1);
        if (!paused)
        {
            bool moving = latchedForward != 0f || latchedRight != 0f;
            driver.Context.Moving = moving;
            driver.Context.Grounded = grounded;
            driver.Context.Sprinting = latchedSprint;
            float walkSpeed = MathF.Max(0.1f, motor.MoveSpeed);
            float runSpeed = walkSpeed * RunSpeedMultiplier;
            float gait = Math.Clamp((horizSpeed - walkSpeed * 0.85f) / MathF.Max(0.01f, runSpeed - walkSpeed * 0.85f), 0f, 1f);
            driver.Gait = dodgeTimer > 0f ? 0f : gait;
            Vector3 leftTarget = new Vector3(-0.14f, ikTargetLeftY, 0f);
            Vector3 rightTarget = new Vector3(0.14f, ikTargetRightY, 0f);
            driver.Update(dt, ikEnabled && ikTargetsValid, leftTarget, rightTarget, SlopeIkRootDrop);

            if (driver.CurrentState != lastState)
            {
                stateChanges++;
                lastState = driver.CurrentState;
            }

            // Third-person follow camera smoothing.
            Vector3 desiredOffset = RotateY(new Vector3(0f, 2.2f, 4.8f), yaw);
            Vector3 desiredPos = position + desiredOffset;
            float k = 1f - MathF.Exp(-7f * MathF.Max(dt, 0.0001f));
            camPos = Vector3.Lerp(camPos, desiredPos, k);
            camTarget = Vector3.Lerp(camTarget, position + new Vector3(0f, 0.45f, 0f), k);
            ActionSliceGameState.PublishCamera(camPos, camTarget);
            Vector3 leftIkWorldPos = Vector3.Transform(leftTarget, lastModel);
            Vector3 rightIkWorldPos = Vector3.Transform(rightTarget, lastModel);
            ActionSliceGameState.PublishSkin(
                lastModel,
                driver.SkinMatrices,
                driver.BoneModelWorlds,
                ikValid: ikEnabled && ikTargetsValid,
                leftIkWorld: leftIkWorldPos,
                rightIkWorld: rightIkWorldPos,
                hasCapsule: motor.Radius > 0f,
                capCenter: position,
                capRadius: motor.Radius > 0f ? motor.Radius : 0.35f,
                capHalfHeight: motor.HalfHeight > 0f ? motor.HalfHeight : 0.55f);
        }
        Publish();
    }

    private void Publish()
    {
        var snap = new ActionSliceSnapshot
        {
            Active = skillReady && initError.Length == 0,
            Position = position,
            Speed = horizSpeed,
            Grounded = grounded,
            GroundNormalY = grounded ? groundNormal.Y : 1f,
            SlopeDegrees = grounded ? MathF.Acos(Math.Clamp(groundNormal.Y, -1f, 1f)) * (180f / MathF.PI) : 0f,
            IkApplied = driver != null && driver.IkApplied && ikEnabled,
            IkError = driver != null ? driver.IkMaxError : 0f,
            Combo = combo,
            Stamina = stamina,
            JumpCount = jumpCount,
            Paused = project != null && project.Paused,
            PauseToggles = project != null ? project.PauseToggleCount : 0,
            Dodging = dodgeTimer > 0f,
            AttackStarted = attackStarted,
            DodgeStarted = dodgeStarted,
            Error = initError,
        };
        if (driver != null)
        {
            snap.State = driver.CurrentStateName;
            snap.Montage = driver.ActiveMontageName;
            snap.MontageWeight = driver.MontageWeight;
            snap.ActiveHitboxes = driver.ActiveHitboxes;
            snap.ActiveNotifyStates = driver.ActiveNotifyStates;
            snap.Footsteps = driver.FootstepCount;
            snap.AttackSfx = driver.AttackSfxCount;
            snap.DodgeSfx = driver.DodgeSfxCount;
            snap.HitboxBegins = driver.HitboxBeginCount;
            snap.HitboxEnds = driver.HitboxEndCount;
            snap.DodgeBegins = driver.DodgeBeginCount;
            snap.DodgeEnds = driver.DodgeEndCount;
            snap.Interrupts = driver.InterruptOnDodgeCount;
            snap.StateTransitions = driver.StateTransitionCount;
            snap.LastFromState = driver.LastFromStateKey;
            snap.LastToState = driver.LastToStateKey;
            snap.InertializerActive = driver.InertializerActive;
            attackInterrupted = driver.InterruptOnDodgeCount > 0;
        }
        snap.StateChanges = stateChanges;
        ActionSliceGameState.PublishSnapshot(snap);
    }

    public override void OnDestroy()
    {
        driver?.Dispose();
        driver = null;
        skillReady = false;
        ActionSliceGameState.SetActive(false);
        ActionSliceGameState.Reset();
    }
}
