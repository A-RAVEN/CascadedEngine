using Fixture.Counter;
using Scripting.Managed;

namespace Fixture.Sampler;

public interface ISampler
{
    int Id { get; }
    int Events { get; }
    ICounter Counter { get; }
}

public static class Samplers
{
    private static int nextId;

    public static void Register(GameModules modules, string version) =>
        modules.Add<ISampler, ICounter>(counter =>
        {
            string failure = Environment.GetEnvironmentVariable("CASCADED_GAME_MODULE_FACTORY_FAILURE");
            switch (failure)
            {
                case "throw":
                    ModuleReadings.Record($"failure {version} sampler=throw");
                    throw new InvalidOperationException("fixture sampler factory failed");
                case "null":
                    ModuleReadings.Record($"failure {version} sampler=null");
                    return null;
                default:
                    return new Sampler(version, ++nextId, counter);
            }
        });

    private sealed class Sampler : ISampler, IDisposable
    {
        private readonly string version;
        public int Id { get; }
        public int Events { get; private set; }
        public ICounter Counter { get; }

        internal Sampler(string version, int id, ICounter counter)
        {
            this.version = version;
            Id = id;
            Counter = counter;
            Counters.Pulsed += CountEvent;
            ModuleReadings.Record($"create {version} sampler={Id} counter={Counter.Id}");
        }

        private void CountEvent() => ModuleReadings.Record($"event {version} sampler={Id} count={++Events}");

        public void Dispose()
        {
            Counters.Pulsed -= CountEvent;
            ModuleReadings.Record($"dispose {version} sampler={Id}");
            if (Environment.GetEnvironmentVariable("CASCADED_GAME_MODULE_THROW_DISPOSE") == "1")
                throw new InvalidOperationException("fixture sampler disposal failed");
        }
    }
}
