using System;
using System.Numerics;
using Cascaded.Jolt;
using Scripting.Managed;

public sealed class Game : IGameScript, IWorkerConsumer
{
    private NativeWorkers workers;
    private JoltRuntime runtime;
    private JoltWorld persistent;
    private JoltWorld temporary;
    private PlayLifetime previous;

    public void InitializeWorkers(NativeWorkers value) => workers = value;

    public void OnEngineReady()
    {
        runtime = JoltRuntime.Create(workers);
        persistent = runtime.CreateWorld();
        persistent.AddBox(new(0, -0.5f, 0), new(10, 0.5f, 10), false);
        var body = persistent.AddBox(new(0, 5, 0), new(0.5f), true);
        float start = body.Pose.Position.Y;
        for (int i = 0; i < 240; ++i) persistent.Step(1f / 60);
        float end = body.Pose.Position.Y;
        if (start != 5 || Math.Abs(end - 0.5f) > 0.03f) throw new Exception($"Unexpected height {end}");
        Console.WriteLine($"Jolt height {start} -> {end}, tolerance 0.03");
        if (Environment.GetEnvironmentVariable("JOLT_REJECT_CANDIDATE") == "1")
            throw new Exception("Jolt candidate failure");
    }

    public void OnStart()
    {
        // Keep the following updates active after the drop test has gone to sleep.
        persistent.AddBox(new(2, 10, 0), new(0.5f), true);
        persistent.Step(1f / 60);
    }

    public void OnUpdate(GameUpdateContext update)
    {
        persistent.Step(1f / 60);
        if (update.Play == null || update.Play == previous) return;
        if (temporary != null)
        {
            try { temporary.Step(1f / 60); throw new Exception("World survived play"); }
            catch (ObjectDisposedException) {}
        }
        temporary = runtime.CreateWorld();
        if (!update.Play.TryRegister(temporary)) throw new Exception("Inactive play");
        temporary.Step(1f / 60);
        previous = update.Play;
    }
}
