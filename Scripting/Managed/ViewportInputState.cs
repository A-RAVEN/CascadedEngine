namespace Scripting.Managed;

/// <summary>
/// Pure-runtime viewport navigation &amp; pointer snapshot decoupled from ImGui bindings.
/// Produced either by StandaloneWindowNavigationTracker (player/popup) or converted from
/// ImGui's SceneViewRect inside Scripting.Editor.dll.
/// </summary>
internal struct ViewportInputState
{
    public float x;
    public float y;
    public float width;
    public float height;
    public float orbitX;
    public float orbitY;
    public float altOrbitX;
    public float altOrbitY;
    public float panX;
    public float panY;
    public float zoom;
    public float moveRight;
    public float moveUp;
    public float moveForward;
    public float deltaSeconds;
    public float pointerX;
    public float pointerY;
    public uint navFlags;
}
