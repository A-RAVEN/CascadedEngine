using System;

namespace Scripting.Managed.Scene;

public sealed class Camera
{
    public float VerticalFovDegrees = 60f;
    public float NearClip = 0.05f;
    public float FarClip = 1000f;

    internal Camera Snapshot() => (Camera)MemberwiseClone();

    public string InvalidField =>
        !(VerticalFovDegrees > 0 && VerticalFovDegrees < 180) ? "verticalFovDegrees" :
        !(NearClip > 0 && float.IsFinite(NearClip)) ? "nearClip" :
        !(FarClip > NearClip && float.IsFinite(FarClip)) ? "farClip" : null;
}
