using Scripting.Managed.Scene;

namespace B;

[SceneComponent("fixture.zone", Version = 3)]
public struct BoxCollider
{
    public int Layer = 47;
    public BoxCollider() { }
}
