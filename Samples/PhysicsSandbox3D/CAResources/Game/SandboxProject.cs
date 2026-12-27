using System;
using System.Linq;
using System.Numerics;
using Cascaded.Jolt;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.PhysicsSandbox3D;

public sealed class SandboxProject : IGameScript, IWorkerConsumer, IProjectRendering, IProjectSceneComponents
{
    private NativeWorkers workers;
    private JoltRuntime runtime;
    private PlayLifetime activePlay;
    private JoltSceneWorld playWorld;
    private CharacterController3D character;
    private readonly ThirdPersonCamera3D playCamera = new();
    private readonly object playLock = new();

    internal ThirdPersonCamera3D ActivePlayCamera
    {
        get { lock (playLock) return activePlay != null && playWorld != null ? playCamera : null; }
    }

    public void InitializeWorkers(NativeWorkers value) => workers = value;

    public void RegisterSceneComponents(SceneComponentRegistry registry)
    {
        JoltSceneComponents.Register(registry);
        if (registry.Find(TransformParent.ComponentId) == null)
            global::Cascaded.Generated.GameScripts.SceneComponents.Register(registry);
    }

    public void RegisterPipelines(RenderPipelines pipelines)
    {
        pipelines.RegisterGraph(ViewportPurpose.Preview, () => new SandboxRenderer(this));
        pipelines.RegisterGraph(ViewportPurpose.Game, () => new SandboxRenderer(this));
    }

    public void OnEngineReady() { }
    public void OnStart() { }

    private sealed class SessionCleanup(Action onDispose) : IDisposable
    {
        private Action callback = onDispose;
        public void Dispose() => System.Threading.Interlocked.Exchange(ref callback, null)?.Invoke();
    }

    public void OnUpdate(GameUpdateContext update)
    {
        if (update.Play == null)
        {
            CleanupPlaySession();
            return;
        }

        lock (playLock)
        {
            if (activePlay != update.Play)
            {
                CleanupPlaySessionLocked();
                var scene = SceneRuntime.Active;
                if (scene == null || workers == null) return;

                runtime ??= JoltRuntime.Create(workers);
                var registry = SceneComponentRegistry.Active;
                playWorld = JoltSceneWorld.Create(runtime, scene, registry);
                activePlay = update.Play;

                var playerEntity = scene.Entities.FirstOrDefault(e =>
                    e != null && registry != null &&
                    registry.Find(CharacterMotor3D.ComponentId) != null &&
                    e.TryGetComponent<CharacterMotor3D>(out _, registry));
                if (playerEntity != null)
                {
                    character = CharacterController3D.Attach(playWorld, playerEntity, registry: registry);
                    playCamera.Reset(character.State.Position);
                }

                var sessionWorld = playWorld;
                var sessionPlay = activePlay;
                var cleanup = new SessionCleanup(() =>
                {
                    lock (playLock)
                    {
                        if (ReferenceEquals(activePlay, sessionPlay))
                        {
                            activePlay = null;
                            character = null;
                            playWorld = null;
                        }
                    }
                    sessionWorld.Dispose();
                });
                if (!sessionPlay.TryRegister(cleanup))
                {
                    cleanup.Dispose();
                    return;
                }
            }

            if (playWorld == null) return;

            if (character != null && update.Input != null)
                character.LatchInput(update.Input);

            if (update.Simulation != null)
            {
                playWorld.Step(update.Simulation, update.DeltaSeconds,
                    beforePhysicsStep: step => character?.StepFixed((float)step.FixedDeltaSeconds));
            }
            else
            {
                float dt = Math.Clamp((float)update.DeltaSeconds, 1f / 240f, 1f / 30f);
                character?.StepFixed(dt);
                playWorld.StepFixed(dt);
            }

            if (character != null)
                playCamera.Update(character.State.Position, playWorld, (float)update.DeltaSeconds);
        }
    }

    private void CleanupPlaySession()
    {
        lock (playLock) CleanupPlaySessionLocked();
    }

    private void CleanupPlaySessionLocked()
    {
        activePlay = null;
        character = null;
        if (playWorld != null)
        {
            playWorld.Dispose();
            playWorld = null;
        }
    }
}
