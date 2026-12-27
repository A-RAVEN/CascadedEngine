using Scripting.Managed.Scene;

public enum BodyMode { Fixed = 4, Dynamic = 11 }

[SceneComponent("fixture.body")]
public struct Body
{
    public bool Awake = true;
    public int Layer = 8;
    public float Mass = 5.5f;
    public BodyMode Mode = BodyMode.Dynamic;
    public Body() { }
}

[SceneComponent("fixture.tag")]
public struct Tag
{
    public string Label = "default";
    public Tag() { }
}

public static class ComponentSetup
{
    public static void Install(SceneComponentRegistry registry)
    {
        Cascaded.Generated.Fixture.Counter.SceneComponents.Register(registry);
        Cascaded.Generated.Fixture.Sampler.SceneComponents.Register(registry);
        Cascaded.Generated.GameScripts.SceneComponents.Register(registry);
    }
}
