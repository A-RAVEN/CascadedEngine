using System;
using System.Globalization;
using System.IO;
using System.Numerics;
using System.Text;
using Cascaded.Animation;
using Cascaded.Audio;
using Cascaded.Jolt;
using Cascaded.Rendering;
using Cascaded.RuntimeUI;
using Scripting.Managed;
using Scripting.Managed.Input;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.ActionVerticalSlice3D;

/// <summary>
/// ActionVerticalSlice3D project entry: wires Jolt scene world, gameplay session lifetime, audio cues,
/// RuntimeUI HUD/pause overlay and per-frame telemetry output. Animation/rendering live in
/// <see cref="ActionPlayerController"/> and <see cref="ActionSliceRenderer"/>.
/// </summary>
public sealed class ActionSliceProject : IGameScript, IWorkerConsumer, IProjectRendering, IProjectSceneComponents
{
    internal static ActionSliceProject Current { get; private set; }

    private NativeWorkers workers;
    private JoltRuntime runtime;
    private PlayLifetime activePlay;
    private JoltSceneWorld playWorld;
    private AudioSceneWorld audioWorld;
    private RuntimeUiContext uiContext;
    private RuntimeUiDataModel hudModel;
    private volatile bool paused;
    private int pauseToggleCount;
    private int frameCounter;
    private int cachedPauseRevision = -1;
    private InputActionId pauseActionId = InputActionId.Invalid;
    private readonly object playLock = new();
    private readonly System.Collections.Generic.HashSet<string> loggedAudioErrors = new(StringComparer.OrdinalIgnoreCase);
    private int lastExtraSubmits;
    private int lastUiExtraSubmits;
    private int lastDraws;
    private int lastSkinnedDraws;
    private bool lastShadowEnabled;
    private int lastStructAllocs;
    private bool lastHudRendered;

    internal JoltSceneWorld PlayWorld { get { lock (playLock) return activePlay != null ? playWorld : null; } }
    internal bool Paused => paused;
    internal int PauseToggleCount => pauseToggleCount;

    public void InitializeWorkers(NativeWorkers value) => workers = value;

    public void RegisterSceneComponents(SceneComponentRegistry registry)
    {
        Current = this;
        JoltSceneComponents.Register(registry);
        AnimationSceneComponents.Register(registry);
        RenderingSceneComponents.Register(registry);
        AudioSceneComponents.Register(registry);
        UiSceneComponents.Register(registry);
        UiAssetCreators.Register();
        if (registry.Find(ActionAnimationRefs.ComponentId) == null)
            global::Cascaded.Generated.GameScripts.SceneComponents.Register(registry);
    }

    public void RegisterPipelines(RenderPipelines pipelines)
    {
        ForwardPbrPipelines.Register(
            pipelines,
            () => new ActionSliceRenderer(this, ViewportPurpose.Preview),
            () => new ActionSliceRenderer(this, ViewportPurpose.Game));
    }

    public void OnEngineReady() { Current = this; }
    public void OnStart()
    {
        Current = this;
        RegisterSessionInputMap();
    }

    private static void RegisterSessionInputMap()
    {
        var defaults = ActionSliceInputMap.CreateDefault();
        var loaded = ActionSliceInputMap.LoadConfigured(out _);
        GameInputSystem.SetActionMap(loaded, defaults);
    }

    private sealed class SessionCleanup(Action onDispose) : IDisposable
    {
        private Action callback = onDispose;
        public void Dispose() => System.Threading.Interlocked.Exchange(ref callback, null)?.Invoke();
    }

    public void OnUpdate(GameUpdateContext update)
    {
        Current = this;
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
                paused = false;
                pauseToggleCount = 0;
                frameCounter = 0;
                cachedPauseRevision = -1;
                pauseActionId = InputActionId.Invalid;
                RegisterSessionInputMap();
                ActionSliceGameState.Reset();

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

                InitializePlayUiLocked(scene.ContentRoot);
                ActionSliceGameState.SetActive(true);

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
                            playWorld = null;
                            audioWorld = null;
                            uiContext = null;
                            hudModel = null;
                            paused = false;
                        }
                    }
                    ActionSliceGameState.Reset();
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

            var actions = update.Actions;
            if (actions != null && actions.Count > 0)
            {
                if (actions.Revision != cachedPauseRevision)
                {
                    cachedPauseRevision = actions.Revision;
                    actions.TryGetId(ActionSliceInputMap.Pause, out pauseActionId);
                }
                if (actions.Get(pauseActionId).Button.Pressed)
                {
                    paused = !paused;
                    pauseToggleCount++;
                    if (uiContext != null) uiContext.ModalOpen = paused;
                }
            }

            if (!paused)
            {
                if (update.Simulation != null)
                    playWorld.Step(update.Simulation, update.DeltaSeconds);
                else
                    playWorld.StepFixed(Math.Clamp((float)update.DeltaSeconds, 1f / 240f, 1f / 30f));
            }

            if (audioWorld != null)
            {
                Vector3 eye = new(0f, 2.4f, 10f);
                Vector3 fwd = new(0f, -0.1f, -1f);
                if (ActionSliceGameState.TryGetCamera(out var cam))
                {
                    eye = cam.Position;
                    fwd = cam.Forward;
                }
                audioWorld.Update(update.DeltaSeconds, paused: paused, listenerOverridePos: eye, listenerOverrideForward: fwd);
            }
        }
    }

    internal void PlayCue(string cuePath, Vector3 position, float volumeScale = 1f)
    {
        try
        {
            lock (playLock)
            {
                if (audioWorld == null) return;
                audioWorld.PlayCueAt(cuePath, position, volumeScale);
            }
        }
        catch (Exception ex)
        {
            if (loggedAudioErrors.Add(cuePath ?? string.Empty))
                Console.Error.WriteLine($"[ActionVerticalSlice3D][Audio] PlayCueAt('{cuePath}') failed: {ex.Message}");
        }
    }

    /// <summary>Called by the Game viewport pipeline at the end of the single frame graph (RuntimeUI HUD overlay).</summary>
    internal bool RenderPlayUiOverlay(
        ViewportFrame frame, RuntimeUiGpuRenderer uiRenderer,
        int extraSubmits, int uiExtraSubmits, int draws, int skinnedDraws, bool shadowEnabled, int structAllocs)
    {
        lock (playLock)
        {
            lastExtraSubmits = extraSubmits;
            lastUiExtraSubmits = uiExtraSubmits;
            lastDraws = draws;
            lastSkinnedDraws = skinnedDraws;
            lastShadowEnabled = shadowEnabled;
            lastStructAllocs = structAllocs;
            frameCounter++;
            lastHudRendered = false;
            if (activePlay == null)
            {
                return true;
            }
            if (uiContext == null || uiContext.IsDisposed)
            {
                EmitTelemetry(ActionSliceGameState.CaptureSnapshot(), null);
                return true;
            }
            var snap = ActionSliceGameState.CaptureSnapshot();
            if (!snap.Active)
            {
                // EntityBehavior has not ticked yet (first play frame): still show HUD defaults.
                snap = new ActionSliceSnapshot { Active = true };
            }
            if (snap.Paused != paused) snap.Paused = paused;
            UpdateHudModel(snap);
            uiContext.SetViewport((int)frame.Width, (int)frame.Height, 1.0f);
            uiContext.Update(frame.Navigation.DeltaSeconds > 0f ? frame.Navigation.DeltaSeconds : 0.0);
            bool ok = uiRenderer.RenderOverlay(frame, uiContext);
            lastHudRendered = ok;
            EmitTelemetry(snap, uiRenderer);
            return ok;
        }
    }

    private void UpdateHudModel(ActionSliceSnapshot snap)
    {
        if (hudModel == null) return;
        string montage = string.IsNullOrEmpty(snap.Montage)
            ? "Montage 无"
            : string.Format(CultureInfo.InvariantCulture, "Montage {0} {1:F2}", snap.Montage, snap.MontageWeight);
        hudModel.SetString("state_text", snap.Paused ? "Paused" : snap.State);
        hudModel.SetString("speed_text", string.Format(CultureInfo.InvariantCulture, "速度 {0:F1} m/s", snap.Speed));
        hudModel.SetString("montage_text", montage);
        hudModel.SetString("stamina_text", string.Format(CultureInfo.InvariantCulture, "体力 {0:F0} | 连击 {1}", snap.Stamina, snap.Combo));
        hudModel.SetString("hitbox_text", string.Format(CultureInfo.InvariantCulture, "Hitbox {0} | Interrupt {1}", snap.ActiveHitboxes, snap.Interrupts));
        hudModel.SetString("ik_text", snap.IkApplied
            ? string.Format(CultureInfo.InvariantCulture, "IK 斜坡贴地 {0:F1}°", snap.SlopeDegrees)
            : "IK 平地步态");
        hudModel.SetBool("is_paused", snap.Paused);
    }

    private void EmitTelemetry(ActionSliceSnapshot snap, RuntimeUiGpuRenderer uiRenderer)
    {
        var sb = new StringBuilder(512);
        var inv = CultureInfo.InvariantCulture;
        sb.Append("ACTION_SLICE_TELEMETRY {");
        sb.Append("\"frame\":").Append(frameCounter.ToString(inv));
        sb.Append(",\"active\":").Append(snap.Active ? "true" : "false");
        sb.Append(",\"state\":\"").Append(Escape(snap.State)).Append('"');
        sb.Append(",\"montage\":\"").Append(Escape(snap.Montage)).Append('"');
        sb.Append(",\"montageWeight\":").Append(snap.MontageWeight.ToString("F3", inv));
        sb.Append(",\"hitboxes\":").Append(snap.ActiveHitboxes.ToString(inv));
        sb.Append(",\"notifyStates\":").Append(snap.ActiveNotifyStates.ToString(inv));
        sb.Append(",\"paused\":").Append(snap.Paused ? "true" : "false");
        sb.Append(",\"pos\":[").Append(snap.Position.X.ToString("F3", inv)).Append(',')
            .Append(snap.Position.Y.ToString("F3", inv)).Append(',')
            .Append(snap.Position.Z.ToString("F3", inv)).Append(']');
        sb.Append(",\"speed\":").Append(snap.Speed.ToString("F3", inv));
        sb.Append(",\"grounded\":").Append(snap.Grounded ? "true" : "false");
        sb.Append(",\"groundNormalY\":").Append(snap.GroundNormalY.ToString("F4", inv));
        sb.Append(",\"slopeDegrees\":").Append(snap.SlopeDegrees.ToString("F2", inv));
        sb.Append(",\"ik\":").Append(snap.IkApplied ? "true" : "false");
        sb.Append(",\"ikError\":").Append(snap.IkError.ToString("F4", inv));
        sb.Append(",\"footsteps\":").Append(snap.Footsteps.ToString(inv));
        sb.Append(",\"attackSfx\":").Append(snap.AttackSfx.ToString(inv));
        sb.Append(",\"dodgeSfx\":").Append(snap.DodgeSfx.ToString(inv));
        sb.Append(",\"hitboxBegins\":").Append(snap.HitboxBegins.ToString(inv));
        sb.Append(",\"hitboxEnds\":").Append(snap.HitboxEnds.ToString(inv));
        sb.Append(",\"dodgeBegins\":").Append(snap.DodgeBegins.ToString(inv));
        sb.Append(",\"dodgeEnds\":").Append(snap.DodgeEnds.ToString(inv));
        sb.Append(",\"interrupts\":").Append(snap.Interrupts.ToString(inv));
        sb.Append(",\"dodging\":").Append(snap.Dodging ? "true" : "false");
        sb.Append(",\"stateChanges\":").Append(snap.StateChanges.ToString(inv));
        sb.Append(",\"stateTransitions\":").Append(snap.StateTransitions.ToString(inv));
        sb.Append(",\"lastFrom\":\"").Append(Escape(snap.LastFromState)).Append('"');
        sb.Append(",\"lastTo\":\"").Append(Escape(snap.LastToState)).Append('"');
        sb.Append(",\"inertializer\":").Append(snap.InertializerActive ? "true" : "false");
        sb.Append(",\"stamina\":").Append(snap.Stamina.ToString("F1", inv));
        sb.Append(",\"combo\":").Append(snap.Combo.ToString(inv));
        sb.Append(",\"jumps\":").Append(snap.JumpCount.ToString(inv));
        sb.Append(",\"pauseToggles\":").Append(snap.PauseToggles.ToString(inv));
        sb.Append(",\"attackStarted\":").Append(snap.AttackStarted ? "true" : "false");
        sb.Append(",\"dodgeStarted\":").Append(snap.DodgeStarted ? "true" : "false");
        sb.Append(",\"error\":\"").Append(Escape(snap.Error)).Append('"');
        sb.Append(",\"extraSubmits\":").Append(lastExtraSubmits.ToString(inv));
        sb.Append(",\"uiExtraSubmits\":").Append(lastUiExtraSubmits.ToString(inv));
        sb.Append(",\"structAllocs\":").Append(lastStructAllocs.ToString(inv));
        sb.Append(",\"draws\":").Append(lastDraws.ToString(inv));
        sb.Append(",\"skinnedDraws\":").Append(lastSkinnedDraws.ToString(inv));
        sb.Append(",\"shadow\":").Append(lastShadowEnabled ? "true" : "false");
        sb.Append(",\"hud\":").Append(lastHudRendered ? "true" : "false");
        sb.Append(",\"uiDraws\":").Append((uiRenderer?.LastDrawCallCount ?? 0).ToString(inv));
        sb.Append('}');
        Console.WriteLine(sb.ToString());
    }

    private static string Escape(string s)
    {
        if (string.IsNullOrEmpty(s)) return string.Empty;
        return s.Replace("\\", "\\\\").Replace("\"", "\\\"");
    }

    private void InitializePlayUiLocked(string contentRoot)
    {
        if (string.IsNullOrWhiteSpace(contentRoot)) return;
        string hudPath = Path.Combine(contentRoot, "UI", "Hud.rml");
        if (!File.Exists(hudPath)) return;
        RuntimeUiContext created = null;
        try
        {
            created = new RuntimeUiContext("ActionHud", contentRoot, 1280, 720, 1.0f);
            created.TryLoadDefaultSystemFonts();
            var model = created.CreateDataModel("hud")
                .BindString("state_text", "Idle")
                .BindString("speed_text", "速度 0.0 m/s")
                .BindString("montage_text", "Montage 无")
                .BindString("stamina_text", "体力 100 | 连击 0")
                .BindString("hitbox_text", "Hitbox 0 | Interrupt 0")
                .BindString("ik_text", "IK 平地步态")
                .BindBool("is_paused", false)
                .BindAction("resume", _ => SetPausedLocked(false))
                .Seal();
            created.LoadDocument("UI/Hud.rml", showImmediately: true);
            created.Update(0.0);
            uiContext = created;
            hudModel = model;
            created = null;
        }
        catch (Exception ex)
        {
            Console.Error.WriteLine($"[ActionVerticalSlice3D][UI] HUD init failed: {ex.Message}");
            created?.Dispose();
            uiContext = null;
            hudModel = null;
        }
    }

    private void SetPausedLocked(bool value)
    {
        if (paused == value) return;
        paused = value;
        pauseToggleCount++;
        if (uiContext != null) uiContext.ModalOpen = value;
    }

    private void CleanupPlaySession()
    {
        lock (playLock) CleanupPlaySessionLocked();
    }

    private void CleanupPlaySessionLocked()
    {
        activePlay = null;
        paused = false;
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
        ActionSliceGameState.Reset();
    }
}
