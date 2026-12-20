using System;
using System.Numerics;
using System.Text.Json;
using Scripting.Managed;
using Scripting.Managed.Scene;

public sealed class ComponentProbe : IGameScript, IProjectSceneComponents
{
    public void RegisterSceneComponents(SceneComponentRegistry registry) => ComponentSetup.Install(registry);
    public void OnEngineReady() { }
    public void OnStart() => Check("START");
    public void OnUpdate(GameUpdateContext update)
    {
        if (Environment.GetEnvironmentVariable("CA_COMPONENT_READ") != "1") return;
        Environment.SetEnvironmentVariable("CA_COMPONENT_READ", null);
        Check("CURRENT");
    }

    private static void Check(string marker)
    {
        var table = SceneComponentRegistry.Current;
        var box = table.Get<A.BoxCollider>();
        var other = table.Get<B.BoxCollider>();
        var shape = box.With(box.CreateDefault(), "Extents", new Vector3(11, 13, 17));
        using var data = JsonDocument.Parse(box.Encode(shape));
        var value = other.With(other.CreateDefault(), "Layer", 91);
        if (table.Items.Count != 3 || box.Id != "fixture.box" || other.Id != "fixture.zone" ||
            box.Decode(data.RootElement).Extents != new Vector3(11, 13, 17) || other.Get<int>(value, "Layer") != 91 ||
            table.Get<Body>().CreateDefault().Mode != BodyMode.Dynamic)
            throw new Exception("Invalid scene component table");
        Environment.SetEnvironmentVariable("CA_COMPONENT_" + marker,
            FixtureVersion.Name + "," + other.CreateDefault().Layer + ",11,13,17,91");
    }
}
