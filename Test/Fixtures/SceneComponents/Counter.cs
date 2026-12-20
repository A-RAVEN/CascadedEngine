using System.Numerics;
using Scripting.Managed.Scene;

namespace A;

[SceneComponent("fixture.box", Version = 2)]
public struct BoxCollider
{
    public Vector3 Extents = new(1, 2, 3);
    public bool Trigger = true;
    public BoxCollider() { }
}
