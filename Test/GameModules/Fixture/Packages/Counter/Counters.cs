using Scripting.Managed;

namespace Fixture.Counter;

public interface ICounter
{
    int Id { get; }
    int Count { get; }
    void Pulse();
}

public interface IUnused { }

public static class Counters
{
    private static int nextId;

    public static event Action Pulsed;

    public static void Register(GameModules modules, string version) =>
        modules.Add<ICounter>(() => new Counter(version, ++nextId));

    public static void RegisterUnused(GameModules modules) =>
        modules.Add<IUnused>(() => new Unused());

    private sealed class Counter : ICounter, IDisposable
    {
        private readonly string version;
        public int Id { get; }
        public int Count { get; private set; }

        internal Counter(string version, int id)
        {
            this.version = version;
            Id = id;
            ModuleReadings.Record($"create {version} counter={Id}");
        }

        public void Pulse()
        {
            Count++;
            Pulsed?.Invoke();
        }

        public void Dispose() => ModuleReadings.Record($"dispose {version} counter={Id}");
    }

    private sealed class Unused : IUnused
    {
        internal Unused() => ModuleReadings.Record("create unused");
    }
}

public static class ModuleReadings
{
    public static void Record(string entry)
    {
        string file = Environment.GetEnvironmentVariable("CASCADED_GAME_MODULE_READINGS");
        if (!string.IsNullOrEmpty(file)) File.AppendAllLines(file, [entry]);
        EngineLog.Write(entry);
    }
}
