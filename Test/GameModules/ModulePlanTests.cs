using Scripting.Managed;

internal static class ModulePlanTests
{
    private static int invalidFactoryCalls;

    internal static void Run()
    {
        StableOrder();
        RejectInvalidRegistrations();
        FailedCreationCanRetry(returnNull: false);
        FailedCreationCanRetry(returnNull: true);
        Console.WriteLine("PASS: stable dependency order, pre-factory validation and session rollback");
    }

    private static void StableOrder()
    {
        var plan = new GameModules();
        var order = new List<string>();
        plan.Add<Consumer, Dependency>(dependency =>
        {
            order.Add("consumer");
            return new Consumer(dependency);
        });
        plan.Add<string>(() => { order.Add("first independent"); return "first"; });
        plan.Add(() => { order.Add("dependency"); return new Dependency(); });
        plan.Add<object>(() => { order.Add("second independent"); return new object(); });
        plan.Seal();
        Check.True(order.Count == 0, "Planning called a factory.");

        var session = new GameSession();
        session.StartModules(plan);
        var modules = session.BeginUpdate(0.016).Modules;
        session.StartModules(plan);
        Check.Lines(order, "first independent", "dependency", "consumer", "second independent");
        Check.True(ReferenceEquals(modules.Get<Consumer>().Dependency, modules.Get<Dependency>()),
            "The consumer received a different dependency than the update.");
        Check.True(ReferenceEquals(modules.Get<Consumer>(), session.BeginUpdate(0.016).Modules.Get<Consumer>()),
            "A later update saw a different consumer.");
        Check.True(!modules.TryGet<Unused>(out var unused) && unused == null, "Unused module was available.");
        Check.Failure<KeyNotFoundException>(() => modules.Get<Unused>(), typeof(Unused).FullName);
        session.Lifetime.Finish();
        Check.True(!modules.TryGet<Consumer>(out _), "A finished session still exposes modules.");
        plan.Retire();
    }

    private static void RejectInvalidRegistrations()
    {
        Reject([typeof(FirstProvider), typeof(DuplicateProvider)],
            "Duplicate game module contract", typeof(Dependency).FullName);
        Reject([typeof(FirstProvider), typeof(MissingDependency)],
            "Missing game module dependency", typeof(Consumer).FullName, typeof(Unused).FullName);
        Reject([typeof(FirstProvider), typeof(CircularDependencies)], "Game module dependency cycle",
            $"{typeof(CycleA).FullName} -> {typeof(CycleB).FullName} -> {typeof(CycleA).FullName}");
    }

    private static void Reject(Type[] entries, params string[] details)
    {
        var version = new GameScriptVersion(typeof(ModulePlanTests).Assembly.Location, false);
        try { Check.Failure<InvalidOperationException>(() => version.Instantiate(entries), details); }
        finally { version.Retire(); }
        Check.True(invalidFactoryCalls == 0, "Invalid registration reached a factory.");
    }

    private static void FailedCreationCanRetry(bool returnNull)
    {
        var plan = new GameModules();
        var events = new List<string>();
        bool fail = true;
        plan.Add(() =>
        {
            events.Add("create first");
            return new FirstResource(() => events.Add("dispose first"));
        });
        plan.Add<SecondResource, FirstResource>(_ =>
        {
            events.Add("create second");
            return new SecondResource(() =>
            {
                events.Add("dispose second");
                throw new InvalidOperationException("fixture disposal error");
            });
        });
        plan.Add<LastResource, SecondResource>(_ =>
        {
            events.Add("create last");
            if (!fail) return new LastResource(() => events.Add("dispose last"));
            if (returnNull) return null;
            throw new InvalidOperationException("fixture factory error");
        });
        plan.Seal();
        var failed = new GameSession();
        Check.Failure<InvalidOperationException>(() => failed.StartModules(plan),
            typeof(LastResource).FullName, returnNull ? "returned null" : "fixture factory error");
        failed.Lifetime.Finish();
        failed.Lifetime.Finish();
        Check.True(!failed.BeginUpdate(0.016).Modules.TryGet<FirstResource>(out _),
            "A failed start retained the first instance.");
        Check.Lines(events, "create first", "create second", "create last", "dispose second", "dispose first");

        fail = false;
        events.Clear();
        var retried = new GameSession();
        retried.StartModules(plan);
        var modules = retried.BeginUpdate(0.016).Modules;
        Check.True(modules.TryGet<LastResource>(out _), "Retry did not start the last module.");
        retried.Lifetime.Finish();
        retried.Lifetime.Finish();
        Check.Lines(events, "create first", "create second", "create last", "dispose last", "dispose second", "dispose first");
        Check.True(!modules.TryGet<LastResource>(out _), "Module lookup retained a disposed instance.");
        plan.Retire();
    }

    private sealed class Dependency { }
    private sealed class Unused { }
    private sealed record Consumer(Dependency Dependency);
    private sealed class CycleA { }
    private sealed class CycleB { }

    private sealed class FirstResource(Action dispose) : IDisposable
    {
        public void Dispose() => dispose();
    }

    private sealed class SecondResource(Action dispose) : IDisposable
    {
        public void Dispose() => dispose();
    }

    private sealed class LastResource(Action dispose) : IDisposable
    {
        public void Dispose() => dispose();
    }

    public abstract class Entry : IGameScript, IProjectModules
    {
        public abstract void RegisterModules(GameModules modules);
        public void OnEngineReady() { }
        public void OnStart() { }
        public void OnUpdate(GameUpdateContext update) { }

        protected static T CountFactory<T>(T value)
        {
            invalidFactoryCalls++;
            return value;
        }
    }

    public sealed class FirstProvider : Entry
    {
        public override void RegisterModules(GameModules modules) =>
            modules.Add(() => CountFactory(new Dependency()));
    }

    public sealed class DuplicateProvider : Entry
    {
        public override void RegisterModules(GameModules modules) =>
            modules.Add(() => CountFactory(new Dependency()));
    }

    public sealed class MissingDependency : Entry
    {
        public override void RegisterModules(GameModules modules) =>
            modules.Add<Consumer, Unused>(_ => CountFactory(new Consumer(null)));
    }

    public sealed class CircularDependencies : Entry
    {
        public override void RegisterModules(GameModules modules)
        {
            modules.Add<CycleA, CycleB>(_ => CountFactory(new CycleA()));
            modules.Add<CycleB, CycleA>(_ => CountFactory(new CycleB()));
        }
    }
}
