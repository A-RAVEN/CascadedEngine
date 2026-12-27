using System.Numerics;
using Scripting.Managed.Scene;

namespace Cascaded.Jolt;

[SceneComponent("physics.box_collider")]
public struct BoxCollider3D
{
    public const string ComponentId = "physics.box_collider";
    public Vector3 HalfExtents = new(0.5f, 0.5f, 0.5f);
    public Vector3 Center = Vector3.Zero;
    public int Layer = -1;
    public float Friction = 0.5f;
    public float Restitution = 0.0f;
    public BoxCollider3D() { }
}

[SceneComponent("physics.sphere_collider")]
public struct SphereCollider3D
{
    public const string ComponentId = "physics.sphere_collider";
    public float Radius = 0.5f;
    public Vector3 Center = Vector3.Zero;
    public int Layer = -1;
    public float Friction = 0.5f;
    public float Restitution = 0.0f;
    public SphereCollider3D() { }
}

[SceneComponent("physics.capsule_collider")]
public struct CapsuleCollider3D
{
    public const string ComponentId = "physics.capsule_collider";
    public float HalfHeight = 0.5f;
    public float Radius = 0.35f;
    public Vector3 Center = Vector3.Zero;
    public int Layer = -1;
    public float Friction = 0.5f;
    public float Restitution = 0.0f;
    public CapsuleCollider3D() { }
}

[SceneComponent("physics.rigidbody")]
public struct RigidBody3D
{
    public const string ComponentId = "physics.rigidbody";
    public BodyMotionType Motion = BodyMotionType.Dynamic;
    public float Mass = 1.0f;
    public float LinearDamping = 0.05f;
    public float AngularDamping = 0.05f;
    public float GravityFactor = 1.0f;
    public bool AllowSleeping = true;
    public RigidBody3D() { }
}

public static class JoltSceneComponents
{
    public static void Register(SceneComponentRegistry registry)
    {
        System.ArgumentNullException.ThrowIfNull(registry);
        if (registry.Find(BoxCollider3D.ComponentId) == null)
            global::Cascaded.Generated.Cascaded.Jolt.SceneComponents.Register(registry);
    }
}
