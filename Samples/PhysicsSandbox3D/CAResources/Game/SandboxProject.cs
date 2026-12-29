using System;
using System.IO;
using System.Linq;
using System.Numerics;
using Cascaded.Audio;
using Cascaded.Jolt;
using Cascaded.RuntimeUI;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.PhysicsSandbox3D;

public sealed class SandboxProject : IGameScript, IWorkerConsumer, IProjectRendering, IProjectSceneComponents
{
    private NativeWorkers workers;
    private JoltRuntime runtime;
    private PlayLifetime activePlay;
    private JoltSceneWorld playWorld;
    private AudioSceneWorld audioWorld;
    private RuntimeUiContext uiContext;
    private RuntimeUiDataModel hudModel;
    private CharacterController3D character;
    private bool wasGrounded = true;
    private bool uiPauseMenuOpen;
    private float masterVolume = 1.0f;
    private float sfxVolume = 1.0f;
    private float bgmVolume = 1.0f;
    private float footstepTimer;
    private readonly ThirdPersonCamera3D playCamera = new();
    private readonly System.Collections.Generic.HashSet<string> loggedAudioErrors = new(StringComparer.OrdinalIgnoreCase);
    private readonly object playLock = new();

    internal ThirdPersonCamera3D ActivePlayCamera
    {
        get { lock (playLock) return activePlay != null && playWorld != null ? playCamera : null; }
    }

    internal bool RenderPlayUiOverlay(ViewportFrame frame, RuntimeUiGpuRenderer uiRenderer)
    {
        lock (playLock)
        {
            if (activePlay == null || uiContext == null || uiContext.IsDisposed)
                return true;
            uiContext.SetViewport((int)frame.Width, (int)frame.Height, 1.0f);
            bool escPressed = uiContext.FeedViewportNavigation(frame.Navigation);
            if (escPressed)
            {
                SetPauseMenuOpenLocked(!uiPauseMenuOpen);
            }
            uiContext.PollHotReload(frame.Navigation.DeltaSeconds);
            uiContext.Update(frame.Navigation.DeltaSeconds > 0f ? frame.Navigation.DeltaSeconds : 0.0);
            return uiRenderer.RenderOverlay(frame, uiContext);
        }
    }

    public void InitializeWorkers(NativeWorkers value) => workers = value;

    public void RegisterSceneComponents(SceneComponentRegistry registry)
    {
        JoltSceneComponents.Register(registry);
        AudioSceneComponents.Register(registry);
        UiSceneComponents.Register(registry);
        UiAssetCreators.Register();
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
                    wasGrounded = character.State.IsGrounded;
                    footstepTimer = 0f;
                }

                // Initialize optional Packages/Audio session (auto-silent in headless/agent tests).
                // Runtime assets (.scene, .cue, .aud, .rml, .rcss) live exclusively under CAAssets (scene.ContentRoot);
                // sibling CAResources is only passed as an optional dev-time import fallback when present.
                AudioEngineRuntime audioRt = null;
                try
                {
                    string assetRoot = scene.ContentRoot;
                    string optionalSourceRoot = null;
                    if (!string.IsNullOrWhiteSpace(assetRoot))
                    {
                        string trimmed = Path.TrimEndingDirectorySeparator(assetRoot);
                        string parentDir = Path.GetDirectoryName(trimmed);
                        if (!string.IsNullOrWhiteSpace(parentDir))
                        {
                            string candidate = Path.Combine(parentDir, "CAResources");
                            if (Directory.Exists(candidate) &&
                                !string.Equals(trimmed, candidate, StringComparison.OrdinalIgnoreCase))
                            {
                                optionalSourceRoot = candidate;
                            }
                        }
                    }
                    audioRt = new AudioEngineRuntime(AudioDeviceMode.Real);
                    audioWorld = new AudioSceneWorld(audioRt, scene, registry, optionalSourceRoot, assetRoot, ownsRuntime: true);
                    audioRt = null;
                }
                catch (Exception)
                {
                    audioRt?.Dispose();
                    audioWorld = null;
                }

                // Initialize optional Packages/RuntimeUI HUD & Esc Pause/Audio menu.
                uiPauseMenuOpen = false;
                masterVolume = 1.0f;
                sfxVolume = 1.0f;
                bgmVolume = 1.0f;
                InitializePlayUiLocked(scene.ContentRoot);

                var sessionWorld = playWorld;
                var sessionAudio = audioWorld;
                var sessionUi = uiContext;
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
                            audioWorld = null;
                            uiContext = null;
                            hudModel = null;
                            uiPauseMenuOpen = false;
                        }
                    }
                    sessionUi?.Dispose();
                    sessionAudio?.Dispose();
                    sessionWorld.Dispose();
                });
                if (!sessionPlay.TryRegister(cleanup))
                {
                    cleanup.Dispose();
                    return;
                }
            }

            if (playWorld == null) return;

            bool uiBlocking = uiPauseMenuOpen || (uiContext != null && uiContext.BlocksGameplayInput);
            if (character != null)
            {
                // Always latch zero input when UI blocks gameplay so movement never stays stuck across hover/pause.
                character.LatchInput(!uiBlocking && update.Input != null
                    ? CharacterInput3D.FromSnapshot(update.Input)
                    : default);
            }

            bool effectivePaused = uiPauseMenuOpen || (update.Simulation?.Paused ?? false);
            if (!uiPauseMenuOpen)
            {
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
            }

            if (character != null)
            {
                if (!effectivePaused)
                    playCamera.Update(character.State.Position, playWorld, (float)update.DeltaSeconds);
                var st = character.State;
                float horizSpeed = MathF.Sqrt(st.Velocity.X * st.Velocity.X + st.Velocity.Z * st.Velocity.Z);
                if (hudModel != null)
                {
                    hudModel.SetString("speed_text", $"速度 {horizSpeed:F1} m/s");
                    hudModel.SetBool("is_grounded", st.IsGrounded);
                    hudModel.SetString("state_text", st.IsGrounded ? "地面" : "空中");
                }
                if (audioWorld != null && !effectivePaused)
                {
                    if (wasGrounded && !st.IsGrounded && st.Velocity.Y > 1.5f)
                    {
                        TryPlayCue("Audio/Jump.cue", st.Position);
                    }
                    else if (!wasGrounded && st.IsGrounded)
                    {
                        TryPlayCue("Audio/BoxImpact.cue", st.Position, 0.7f);
                    }
                    if (st.IsGrounded && horizSpeed > 1.2f)
                    {
                        footstepTimer += (float)update.DeltaSeconds;
                        if (footstepTimer >= 0.34f)
                        {
                            footstepTimer = 0f;
                            TryPlayCue("Audio/Footstep.cue", st.Position);
                        }
                    }
                    else
                    {
                        footstepTimer = 0.28f;
                    }
                    wasGrounded = st.IsGrounded;
                }
            }

            if (audioWorld != null)
            {
                var fwd = playCamera.LookTarget - playCamera.EyePosition;
                audioWorld.Update(
                    update.DeltaSeconds,
                    paused: effectivePaused,
                    listenerOverridePos: playCamera.EyePosition,
                    listenerOverrideForward: fwd);
            }
        }
    }

    private void InitializePlayUiLocked(string contentRoot)
    {
        if (string.IsNullOrWhiteSpace(contentRoot)) return;
        string hudPath = Path.Combine(contentRoot, "UI", "SandboxHud.rml");
        if (!File.Exists(hudPath)) return;

        RuntimeUiContext created = null;
        try
        {
            created = new RuntimeUiContext("SandboxHud", contentRoot, 1280, 720, 1.0f);
            created.TryLoadDefaultSystemFonts();
            var model = created.CreateDataModel("hud")
                .BindString("speed_text", "速度 0.0 m/s")
                .BindBool("is_grounded", true)
                .BindString("state_text", "地面")
                .BindBool("is_paused", false)
                .BindFloat("master_volume", masterVolume, v => ApplyVolumeLocked(AudioBus.Master, v, "master_pct", ref masterVolume))
                .BindFloat("sfx_volume", sfxVolume, v => ApplyVolumeLocked(AudioBus.Sfx, v, "sfx_pct", ref sfxVolume))
                .BindFloat("bgm_volume", bgmVolume, v => ApplyVolumeLocked(AudioBus.Bgm, v, "bgm_pct", ref bgmVolume))
                .BindString("master_pct", "100%")
                .BindString("sfx_pct", "100%")
                .BindString("bgm_pct", "100%")
                .BindAction("toggle_pause", _ => SetPauseMenuOpenLocked(!uiPauseMenuOpen))
                .BindAction("resume", _ => SetPauseMenuOpenLocked(false))
                .BindAction("reset_audio", _ => ResetAudioVolumesLocked())
                .Seal();

            created.LoadDocument("UI/SandboxHud.rml", showImmediately: true);
            created.Update(0.0);
            uiContext = created;
            hudModel = model;
            created = null;
        }
        catch (Exception)
        {
            created?.Dispose();
            uiContext = null;
            hudModel = null;
        }
    }

    private void SetPauseMenuOpenLocked(bool open)
    {
        uiPauseMenuOpen = open;
        if (uiContext != null) uiContext.ModalOpen = open;
        hudModel?.SetBool("is_paused", open);
    }

    private void ResetAudioVolumesLocked()
    {
        hudModel?.SetFloat("master_volume", 1.0f);
        hudModel?.SetFloat("sfx_volume", 1.0f);
        hudModel?.SetFloat("bgm_volume", 1.0f);
        ApplyVolumeLocked(AudioBus.Master, 1.0f, "master_pct", ref masterVolume);
        ApplyVolumeLocked(AudioBus.Sfx, 1.0f, "sfx_pct", ref sfxVolume);
        ApplyVolumeLocked(AudioBus.Bgm, 1.0f, "bgm_pct", ref bgmVolume);
    }

    private void ApplyVolumeLocked(AudioBus bus, float value, string pctVar, ref float field)
    {
        float clamped = Math.Clamp(float.IsFinite(value) ? value : 1.0f, 0.0f, 1.0f);
        field = clamped;
        hudModel?.SetString(pctVar, $"{(int)MathF.Round(clamped * 100f)}%");
        audioWorld?.Runtime.SetBusGain(bus, clamped);
    }

    private void TryPlayCue(string cuePath, Vector3 position, float volumeScale = 1f)
    {
        try
        {
            audioWorld?.PlayCueAt(cuePath, position, volumeScale);
        }
        catch (Exception ex)
        {
            if (loggedAudioErrors.Add(cuePath ?? string.Empty))
                Console.Error.WriteLine($"[PhysicsSandbox3D][Audio] PlayCueAt('{cuePath}') failed: {ex.Message}");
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
        uiPauseMenuOpen = false;
        if (uiContext != null)
        {
            uiContext.Dispose();
            uiContext = null;
            hudModel = null;
        }
        if (audioWorld != null)
        {
            audioWorld.Dispose();
            audioWorld = null;
        }
        if (playWorld != null)
        {
            playWorld.Dispose();
            playWorld = null;
        }
    }
}
