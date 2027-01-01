using System;
using System.Collections.Generic;

namespace Scripting.Managed.Scene;

/// <summary>
/// Per-scene runtime scheduler for attached <see cref="EntityBehavior"/> instances (SCRIPT-01).
/// Driven exclusively from <see cref="SceneRuntime.Tick"/> / <see cref="SceneRuntime.DetachTasks"/>
/// so Editor Play (docked + popup) and Standalone Player share identical lifecycle semantics while Editor Edit mode stays completely inert.
/// </summary>
internal sealed class EntityBehaviorHost
{
    private sealed class RuntimeEntry
    {
        internal Entity Entity;
        internal string EntityId;
        internal string ScriptId;
        internal EntityBehavior Instance;
        internal bool Started;
        internal bool Destroyed;
    }

    private static readonly object HostGate = new();
    private static readonly Dictionary<Scene, EntityBehaviorHost> ActiveHosts = new(ReferenceEqualityComparer.Instance);

    internal delegate void BehaviorTimingSink(string scriptId, string entityId, string entityName, double durationMs, bool isFixedUpdate);
    private static volatile BehaviorTimingSink s_timingSink;
    internal static void SetTimingSink(BehaviorTimingSink sink) => s_timingSink = sink;

    private readonly Scene m_scene;
    private readonly Func<EntityBehaviorRegistry> m_registryProvider;
    private readonly List<RuntimeEntry> m_entries = new();
    private readonly Dictionary<(string EntityId, string ScriptId), RuntimeEntry> m_lookup = new();
    private readonly HashSet<(string EntityId, string ScriptId)> m_failedInstantiations = new();
    private readonly FixedStepClock m_fixedClock = new();
    private ulong m_lastSingleStepRequestCount;
    private ulong m_lastResetGeneration;
    private bool m_hasSyncedClock;

    internal int ExceptionCount { get; private set; }
    internal string LastExceptionMessage { get; private set; }

    internal EntityBehaviorHost(Scene scene, Func<EntityBehaviorRegistry> registryProvider = null)
    {
        m_scene = scene ?? throw new ArgumentNullException(nameof(scene));
        m_registryProvider = registryProvider ?? (() => EntityBehaviorRegistry.Active);
    }

    internal static void Tick(Scene scene, GameUpdateContext update)
    {
        if (scene == null) return;
        EntityBehaviorHost host;
        lock (HostGate)
        {
            if (!ActiveHosts.TryGetValue(scene, out host))
            {
                host = new EntityBehaviorHost(scene);
                ActiveHosts[scene] = host;
            }
        }
        host.StepFrame(update);
    }

    internal static void Detach(Scene scene)
    {
        if (scene == null) return;
        EntityBehaviorHost host;
        lock (HostGate)
        {
            if (!ActiveHosts.Remove(scene, out host))
                return;
        }
        host.Shutdown();
    }

    internal static void DetachAll()
    {
        List<EntityBehaviorHost> snapshot;
        lock (HostGate)
        {
            if (ActiveHosts.Count == 0) return;
            snapshot = new List<EntityBehaviorHost>(ActiveHosts.Values);
            ActiveHosts.Clear();
        }
        foreach (var host in snapshot)
            host.Shutdown();
    }

    internal T FindBehavior<T>(Entity entity) where T : EntityBehavior
    {
        if (entity == null) return null;
        for (int i = 0; i < m_entries.Count; ++i)
        {
            var entry = m_entries[i];
            if (entry.Destroyed) continue;
            if ((ReferenceEquals(entry.Entity, entity) || string.Equals(entry.EntityId, entity.Id, StringComparison.Ordinal)) &&
                entry.Instance is T typed)
            {
                return typed;
            }
        }
        return null;
    }

    internal void StepFrame(GameUpdateContext update)
    {
        SyncAttachments();

        // 1. OnStart once per newly attached enabled behavior (creation order).
        for (int i = 0; i < m_entries.Count; ++i)
        {
            var entry = m_entries[i];
            if (entry.Destroyed || entry.Started || !entry.Instance.Enabled) continue;
            entry.Started = true;
            try
            {
                entry.Instance.OnStart();
            }
            catch (Exception ex)
            {
                RecordException(entry.Entity, entry.ScriptId, "OnStart", ex);
            }
        }

        // 2. Synchronized FixedStepClock -> OnFixedUpdate (honors Pause, TimeScale, SingleStepRequestCount without touching update.Simulation).
        SyncAndAdvanceFixedSteps(update);

        // 3. OnUpdate for all active enabled behaviors.
        var sink = s_timingSink;
        double tickToMs = sink != null ? 1000.0 / System.Diagnostics.Stopwatch.Frequency : 0.0;
        for (int i = 0; i < m_entries.Count; ++i)
        {
            var entry = m_entries[i];
            if (entry.Destroyed || !entry.Instance.Enabled) continue;
            long startTs = sink != null ? System.Diagnostics.Stopwatch.GetTimestamp() : 0;
            try
            {
                entry.Instance.OnUpdate(update);
            }
            catch (Exception ex)
            {
                RecordException(entry.Entity, entry.ScriptId, "OnUpdate", ex);
            }
            if (sink != null)
            {
                double elapsedMs = (System.Diagnostics.Stopwatch.GetTimestamp() - startTs) * tickToMs;
                sink(entry.ScriptId, entry.EntityId, entry.Entity?.Name ?? entry.EntityId, elapsedMs, false);
            }
        }
    }

    internal void Shutdown()
    {
        // Reverse creation order OnDestroy, isolated per behavior.
        for (int i = m_entries.Count - 1; i >= 0; --i)
        {
            DestroyEntry(m_entries[i]);
        }
        m_entries.Clear();
        m_lookup.Clear();
        m_failedInstantiations.Clear();
        m_fixedClock.Reset();
        m_lastSingleStepRequestCount = 0;
        m_lastResetGeneration = 0;
        m_hasSyncedClock = false;
    }

    private void SyncAttachments()
    {
        var registry = m_registryProvider?.Invoke();
        var liveKeys = new HashSet<(string EntityId, string ScriptId)>();

        var entities = m_scene.Entities;
        if (entities != null)
        {
            for (int eIdx = 0; eIdx < entities.Count; ++eIdx)
            {
                var entity = entities[eIdx];
                if (entity == null || string.IsNullOrEmpty(entity.Id)) continue;
                var scripts = entity.Scripts;
                if (scripts == null || scripts.Count == 0) continue;

                for (int sIdx = 0; sIdx < scripts.Count; ++sIdx)
                {
                    var scriptData = scripts[sIdx];
                    if (scriptData == null || !scriptData.Enabled) continue;
                    var key = (entity.Id, scriptData.Id);

                    if (m_lookup.ContainsKey(key))
                    {
                        liveKeys.Add(key);
                        continue;
                    }
                    if (m_failedInstantiations.Contains(key))
                        continue;

                    var descriptor = registry?.Find(scriptData.Id);
                    if (descriptor == null)
                        continue;

                    try
                    {
                        var instance = descriptor.CreateInstance(scriptData);
                        instance.Scene = m_scene;
                        instance.Entity = entity;
                        instance.Host = this;
                        instance.Enabled = scriptData.Enabled;

                        var entry = new RuntimeEntry
                        {
                            Entity = entity,
                            EntityId = entity.Id,
                            ScriptId = scriptData.Id,
                            Instance = instance,
                        };
                        m_entries.Add(entry);
                        m_lookup[key] = entry;
                        liveKeys.Add(key);
                    }
                    catch (Exception ex)
                    {
                        m_failedInstantiations.Add(key);
                        RecordException(entity, scriptData.Id, "Instantiate", ex);
                    }
                }
            }
        }

        // Destroy any behaviors whose entity or script attachment was removed/disabled during Play (reverse order).
        // Always scan active entries so unknown or failed-instantiation scripts elsewhere in the scene never mask removal.
        for (int i = m_entries.Count - 1; i >= 0; --i)
        {
            var entry = m_entries[i];
            var key = (entry.EntityId, entry.ScriptId);
            if (!liveKeys.Contains(key))
            {
                DestroyEntry(entry);
                m_lookup.Remove(key);
                m_entries.RemoveAt(i);
            }
        }
    }

    private void SyncAndAdvanceFixedSteps(GameUpdateContext update)
    {
        var sim = update.Simulation;
        if (sim != null)
        {
            if (!m_hasSyncedClock)
            {
                m_hasSyncedClock = true;
                m_lastResetGeneration = sim.ResetGeneration;
            }
            else if (sim.ResetGeneration != m_lastResetGeneration || sim.SingleStepRequestCount < m_lastSingleStepRequestCount)
            {
                m_fixedClock.Reset();
                m_lastSingleStepRequestCount = 0;
                m_lastResetGeneration = sim.ResetGeneration;
            }

            m_fixedClock.FixedDeltaSeconds = sim.FixedDeltaSeconds;
            m_fixedClock.MaxSubStepsPerFrame = sim.MaxSubStepsPerFrame;
            m_fixedClock.MaxFrameDeltaSeconds = sim.MaxFrameDeltaSeconds;
            m_fixedClock.TimeScale = sim.TimeScale;
            m_fixedClock.Paused = sim.Paused;

            ulong currentReqCount = sim.SingleStepRequestCount;
            while (m_lastSingleStepRequestCount < currentReqCount)
            {
                ++m_lastSingleStepRequestCount;
                m_fixedClock.RequestSingleStep();
            }
        }

        double frameDt = double.IsFinite(update.DeltaSeconds) && update.DeltaSeconds >= 0.0
            ? update.DeltaSeconds
            : 0.0;
        m_fixedClock.Advance(frameDt, step =>
        {
            var sink = s_timingSink;
            double tickToMs = sink != null ? 1000.0 / System.Diagnostics.Stopwatch.Frequency : 0.0;
            for (int i = 0; i < m_entries.Count; ++i)
            {
                var entry = m_entries[i];
                if (entry.Destroyed || !entry.Instance.Enabled) continue;
                long startTs = sink != null ? System.Diagnostics.Stopwatch.GetTimestamp() : 0;
                try
                {
                    entry.Instance.OnFixedUpdate(step.FixedDeltaSeconds);
                }
                catch (Exception ex)
                {
                    RecordException(entry.Entity, entry.ScriptId, "OnFixedUpdate", ex);
                }
                if (sink != null)
                {
                    double elapsedMs = (System.Diagnostics.Stopwatch.GetTimestamp() - startTs) * tickToMs;
                    sink(entry.ScriptId, entry.EntityId, entry.Entity?.Name ?? entry.EntityId, elapsedMs, true);
                }
            }
        });
    }

    private void DestroyEntry(RuntimeEntry entry)
    {
        if (entry == null || entry.Destroyed) return;
        entry.Destroyed = true;
        try
        {
            entry.Instance.OnDestroy();
        }
        catch (Exception ex)
        {
            RecordException(entry.Entity, entry.ScriptId, "OnDestroy", ex);
        }
        finally
        {
            entry.Instance.Host = null;
            entry.Instance.Scene = null;
            entry.Instance.Entity = null;
        }
    }

    private void RecordException(Entity entity, string scriptId, string phase, Exception ex)
    {
        ++ExceptionCount;
        string entityLabel = entity != null ? $"{entity.Name} ({entity.Id})" : "<unknown>";
        string msg = $"[EntityBehavior] {phase} failed on entity '{entityLabel}' script '{scriptId}': {ex.GetBaseException().Message}";
        LastExceptionMessage = msg;
        Host.LogFromGame(msg);
    }
}
