using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;

namespace Scripting.Managed.Scene;

/// <summary>Detached immutable data. No script type or callback is retained by a scene snapshot.</summary>
public sealed class SceneComponentData
{
    public string Id { get; }
    public int Version { get; }
    public JsonElement Data { get; }

    internal SceneComponentData(string id, int version, JsonElement data)
    {
        if (string.IsNullOrWhiteSpace(id) || id.Trim() != id || id.Any(char.IsControl))
            throw new SceneFormatException("Invalid component type.");
        if (version < 1) throw new SceneFormatException($"Invalid {id}.version.");
        if (data.ValueKind != JsonValueKind.Object) throw new SceneFormatException($"Expected {id}.data object.");
        Id = id;
        Version = version;
        Data = data.Clone();
    }

    internal static SceneComponentData Create(SceneComponentCodec codec, byte[] bytes)
    {
        using var document = JsonDocument.Parse(bytes);
        return new(codec.Id, codec.Version, document.RootElement);
    }

    public bool Available(SceneComponentRegistry registry) => registry?.Find(Id)?.Version == Version;
}

public sealed partial class Entity
{
    // Structural sharing keeps a read-only render snapshot cheap. All writes replace the entire list.
    public IReadOnlyList<SceneComponentData> Components { get; private set; } = Array.Empty<SceneComponentData>();

    internal void InitializeComponents(IEnumerable<SceneComponentData> records)
    {
        Components = Array.AsReadOnly(records.OrderBy(c => c.Id, StringComparer.Ordinal).ToArray());
    }

    internal SceneComponentData FindComponent(string id) => Components.FirstOrDefault(c => c.Id == id);

    /// <summary>纯数据按 ID 替换/插入/移除单个组件记录（供增量撤销/重做使用，不依赖当前脚本注册表）。</summary>
    internal void SetRawComponent(string id, SceneComponentData record)
    {
        if (string.IsNullOrEmpty(id)) return;
        var filtered = Components.Where(c => !string.Equals(c.Id, id, StringComparison.Ordinal));
        InitializeComponents(record == null ? filtered : filtered.Append(record));
    }

    private static SceneComponentCodec Require(string id, SceneComponentRegistry registry) =>
        (registry ?? SceneComponentRegistry.Current).Find(id) ??
        throw new InvalidOperationException($"Unknown component '{id}'.");

    public void AddDefaultComponent(string id, SceneComponentRegistry registry = null)
    {
        var codec = Require(id, registry);
        if (FindComponent(id) != null) throw new InvalidOperationException($"{Id}: duplicate {id}.");
        AddComponent(codec, codec.DefaultData());
    }

    public bool SetComponentField(string id, string key, JsonElement value, SceneComponentRegistry registry = null)
    {
        var codec = Require(id, registry);
        var record = FindComponent(id);
        if (record?.Version != codec.Version) throw new InvalidOperationException($"{Id}: incompatible {id}.");
        return SetComponent(codec, codec.WithField(record.Data, key, value));
    }

    public bool RemoveComponent(string id, SceneComponentRegistry registry = null) =>
        RemoveComponent(Require(id, registry));

    public void AddComponent<T>(T value, SceneComponentRegistry registry = null) where T : struct
    {
        var codec = (registry ?? SceneComponentRegistry.Current).Get<T>();
        AddComponent(codec, codec.Encode(value));
    }

    internal void AddComponent(SceneComponentCodec codec, byte[] bytes)
    {
        if (FindComponent(codec.Id) != null) throw new InvalidOperationException($"{Id}: duplicate {codec.Id}.");
        var record = SceneComponentData.Create(codec, bytes);
        codec.Validate(record.Data);
        InitializeComponents(Components.Append(record));
    }

    public bool TryGetComponent<T>(out T value, SceneComponentRegistry registry = null) where T : struct
    {
        var codec = (registry ?? SceneComponentRegistry.Current).Get<T>();
        var record = FindComponent(codec.Id);
        value = default;
        if (record == null || record.Version != codec.Version) return false;
        value = codec.Decode(record.Data);
        return true;
    }

    public T GetComponent<T>(SceneComponentRegistry registry = null) where T : struct =>
        TryGetComponent(out T value, registry) ? value : throw new InvalidOperationException($"{Id}: missing or incompatible {typeof(T)}.");

    public void SetComponent<T>(T value, SceneComponentRegistry registry = null) where T : struct
    {
        var codec = (registry ?? SceneComponentRegistry.Current).Get<T>();
        SetComponent(codec, codec.Encode(value));
    }

    internal bool SetComponent(SceneComponentCodec codec, byte[] bytes)
    {
        var previous = FindComponent(codec.Id);
        if (previous?.Version != codec.Version) throw new InvalidOperationException($"{Id}: incompatible {codec.Id}.");
        var record = SceneComponentData.Create(codec, bytes);
        if (codec.Equivalent(previous.Data, record.Data)) return false;
        InitializeComponents(Components.Select(c => c == previous ? record : c));
        return true;
    }

    public bool RemoveComponent<T>(SceneComponentRegistry registry = null) where T : struct =>
        RemoveComponent((registry ?? SceneComponentRegistry.Current).Get<T>());

    internal bool RemoveComponent(SceneComponentCodec codec)
    {
        var record = FindComponent(codec.Id);
        if (record?.Version != codec.Version) return false;
        InitializeComponents(Components.Where(c => c != record));
        return true;
    }
}

public sealed partial class Scene
{
    /// <summary>Check known payloads without rewriting opaque entries or retaining a version.</summary>
    public void ValidateComponents(SceneComponentRegistry registry, SceneComponentRegistry previous = null)
    {
        var plannedParentMigrations = SceneParentLinks.PlanLegacyParentMigrations(this, registry);
        Dictionary<Entity, SceneComponentData> migratedByEntity = null;
        if (plannedParentMigrations.Count > 0)
        {
            migratedByEntity = new Dictionary<Entity, SceneComponentData>(plannedParentMigrations.Count);
            foreach (var (ent, mig) in plannedParentMigrations) migratedByEntity[ent] = mig;
        }

        foreach (var entity in Entities)
        foreach (var record in entity.Components)
        {
            var effective = record;
            if (migratedByEntity != null &&
                string.Equals(record.Id, SceneParentLinks.ComponentId, StringComparison.Ordinal) &&
                migratedByEntity.TryGetValue(entity, out var mig))
            {
                effective = mig;
            }
            if (!effective.Available(registry))
            {
                if (effective.Available(previous))
                    throw new SceneFormatException($"Entity {entity.Id}: missing component {effective.Id} v{effective.Version}.");
                continue;
            }
            try { registry.Find(effective.Id).Validate(effective.Data); }
            catch (InvalidDataException e) { throw new SceneFormatException($"Entity {entity.Id}: {e.Message}", e); }
        }

        // Commit planned legacy parent migrations atomically only after ALL component validations succeed.
        foreach (var (entity, migrated) in plannedParentMigrations)
            entity.SetRawComponent(SceneParentLinks.ComponentId, migrated);
    }
}
