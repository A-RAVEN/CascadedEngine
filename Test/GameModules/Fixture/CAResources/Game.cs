using Fixture.Counter;
using Fixture.Sampler;
using Scripting.Managed;

public sealed class A_SamplerGame : IGameScript, IProjectModules
{
    public void RegisterModules(GameModules modules) => Samplers.Register(modules, FixtureVersion.Name);

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update)
    {
        if (!update.Modules.TryGet<ISampler>(out var sampler)) return;
        var counter = update.Modules.Get<ICounter>();
        counter.Pulse();
        bool shared = ReferenceEquals(sampler.Counter, counter);
        bool unused = update.Modules.TryGet<IUnused>(out _);
        ModuleReadings.Record($"update {FixtureVersion.Name} counter={counter.Id} sampler={sampler.Id} " +
            $"count={counter.Count} events={sampler.Events} shared={shared} unused={unused}");
    }
}

public sealed class Z_CounterGame : IGameScript, IProjectModules
{
    public void RegisterModules(GameModules modules)
    {
        if (!FixtureVersion.MissingCounter)
            Counters.Register(modules, FixtureVersion.Name);
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}
