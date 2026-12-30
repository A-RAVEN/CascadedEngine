using System;
using System.Buffers;
using System.Collections.Generic;
using System.Text.Json;

namespace Scripting.Managed.Scene;

/// <summary>
/// Single-pass O(N) hierarchy snapshot built from transform.parent links, preserving original entity order.
/// Broken parent links and cycle participants are degraded to root display so no entity is ever hidden or causes recursion overflow.
/// </summary>
public sealed class SceneHierarchySnapshot
{
    public IReadOnlyList<Entity> Roots { get; }
    public IReadOnlyDictionary<string, List<Entity>> ChildrenByParent { get; }
    public IReadOnlyDictionary<string, string> EffectiveParentByChild { get; }
    public IReadOnlySet<string> BrokenParentEntityIds { get; }
    public IReadOnlySet<string> CycleEntityIds { get; }
    public IReadOnlySet<string> ConflictEntityIds { get; }

    internal SceneHierarchySnapshot(
        List<Entity> roots,
        Dictionary<string, List<Entity>> childrenByParent,
        Dictionary<string, string> effectiveParentByChild,
        HashSet<string> brokenParentIds,
        HashSet<string> cycleIds,
        HashSet<string> conflictIds)
    {
        Roots = roots;
        ChildrenByParent = childrenByParent;
        EffectiveParentByChild = effectiveParentByChild;
        BrokenParentEntityIds = brokenParentIds;
        CycleEntityIds = cycleIds;
        ConflictEntityIds = conflictIds;
    }
}

/// <summary>
/// Canonical contract for entity parent-child links (`transform.parent` with canonical string field `"ParentId"`).
/// Supports reading legacy single-alias `"parentId"` / `"parentEntityId"`, rejects conflicting multi-alias records explicitly,
/// and never guesses field names by ordinal position.
/// </summary>
public static class SceneParentLinks
{
    public const string ComponentId = "transform.parent";
    public const string CanonicalField = "ParentId";
    private static readonly string[] LegacyAliases = { "parentId", "parentEntityId" };

    public static string NormalizeParentId(string parentId) =>
        string.IsNullOrWhiteSpace(parentId) ? string.Empty : parentId.Trim();

    /// <summary>
    /// Reads parent entity ID from `transform.parent`.
    /// Returns false with conflictDiagnostic if multiple aliases hold conflicting non-empty values.
    /// </summary>
    public static bool TryReadParentId(Entity entity, out string parentId, out string conflictDiagnostic)
    {
        parentId = string.Empty;
        conflictDiagnostic = null;
        if (entity == null) return true;
        var comp = entity.FindComponent(ComponentId);
        if (comp == null || comp.Data.ValueKind != JsonValueKind.Object)
            return true;

        return TryReadParentIdFromJson(comp.Data, entity.Id, out parentId, out conflictDiagnostic);
    }

    internal static bool TryReadParentIdFromJson(JsonElement obj, string entityId, out string parentId, out string conflictDiagnostic)
    {
        parentId = string.Empty;
        conflictDiagnostic = null;
        if (obj.ValueKind != JsonValueKind.Object) return true;

        string foundKey = null;
        string foundVal = string.Empty;
        string conflict = null;

        void Consider(string key)
        {
            if (!obj.TryGetProperty(key, out var prop)) return;
            if (prop.ValueKind == JsonValueKind.Null) return;
            if (prop.ValueKind != JsonValueKind.String)
            {
                conflict ??= $"Entity {entityId}: transform.parent 字段 '{key}' 必须是字符串或 null。";
                return;
            }
            string norm = NormalizeParentId(prop.GetString());
            if (string.IsNullOrEmpty(norm)) return;
            if (string.IsNullOrEmpty(foundVal))
            {
                foundKey = key;
                foundVal = norm;
            }
            else if (!string.Equals(foundVal, norm, StringComparison.Ordinal))
            {
                conflict ??= $"Entity {entityId}: transform.parent 字段 '{foundKey}' ('{foundVal}') 与 '{key}' ('{norm}') 冲突。";
            }
        }

        Consider(CanonicalField);
        foreach (string alias in LegacyAliases) Consider(alias);

        if (conflict != null)
        {
            conflictDiagnostic = conflict;
            parentId = string.Empty;
            return false;
        }
        parentId = foundVal;
        return true;
    }

    public static string ReadParentId(Entity entity) =>
        TryReadParentId(entity, out string pid, out _) ? pid : string.Empty;

    /// <summary>
    /// Checks whether an entity's `transform.parent` record can be edited safely.
    /// Rejects conflicting/malformed records and version-mismatched opaque records so they remain read-only.
    /// </summary>
    public static bool CanEditParentComponent(Entity entity, SceneComponentRegistry registry, out string reason)
    {
        reason = null;
        if (entity == null) return true;
        var existing = entity.FindComponent(ComponentId);
        if (existing == null) return true;

        var codec = registry?.Find(ComponentId);
        if (codec != null && existing.Version != codec.Version)
        {
            reason = $"transform.parent 版本不符（v{existing.Version} / v{codec.Version}），保持只读。";
            return false;
        }
        if (existing.Data.ValueKind != JsonValueKind.Object)
        {
            reason = "transform.parent 数据不是 JSON 对象，保持只读。";
            return false;
        }
        if (!TryReadParentIdFromJson(existing.Data, entity.Id, out _, out string conflict))
        {
            reason = conflict;
            return false;
        }
        return true;
    }

    /// <summary>
    /// Computes legacy single-alias migrations (`parentId` / `parentEntityId` -> `"ParentId"`) without mutating the scene.
    /// Never rewrites opaque unregistered or version-mismatched components.
    /// </summary>
    internal static List<(Entity Entity, SceneComponentData Migrated)> PlanLegacyParentMigrations(Scene scene, SceneComponentRegistry registry)
    {
        var planned = new List<(Entity, SceneComponentData)>();
        if (scene?.Entities == null) return planned;
        var codec = registry?.Find(ComponentId);
        if (codec == null || !HasCanonicalStringField(codec))
            return planned;

        foreach (var entity in scene.Entities)
        {
            if (entity == null) continue;
            var record = entity.FindComponent(ComponentId);
            if (record == null || record.Data.ValueKind != JsonValueKind.Object) continue;
            if (record.Version != codec.Version) continue;

            if (!TryReadParentIdFromJson(record.Data, entity.Id, out string resolvedParent, out string conflict))
                throw new SceneFormatException(conflict);

            bool hasLegacy = false;
            foreach (string alias in LegacyAliases)
            {
                if (record.Data.TryGetProperty(alias, out _)) { hasLegacy = true; break; }
            }
            if (!hasLegacy) continue;

            var migrated = RewriteObjectWithCanonicalField(record.Data, record.Id, record.Version, resolvedParent);
            planned.Add((entity, migrated));
        }
        return planned;
    }

    /// <summary>
    /// Normalizes single-alias legacy `transform.parent` records (`parentId` / `parentEntityId`) to canonical `"ParentId"`
    /// when a matching canonical codec is registered. Conflicting multi-alias records throw `SceneFormatException`.
    /// </summary>
    public static void NormalizeLegacyParentComponents(Scene scene, SceneComponentRegistry registry)
    {
        var planned = PlanLegacyParentMigrations(scene, registry);
        foreach (var (entity, migrated) in planned)
            entity.SetRawComponent(ComponentId, migrated);
    }

    private static SceneComponentData RewriteObjectWithCanonicalField(JsonElement obj, string id, int version, string parentId)
    {
        var buffer = new ArrayBufferWriter<byte>();
        using (var writer = new Utf8JsonWriter(buffer))
        {
            writer.WriteStartObject();
            writer.WriteString(CanonicalField, parentId);
            foreach (var prop in obj.EnumerateObject())
            {
                if (string.Equals(prop.Name, CanonicalField, StringComparison.Ordinal)) continue;
                if (IsLegacyAlias(prop.Name)) continue;
                prop.WriteTo(writer);
            }
            writer.WriteEndObject();
        }
        using var doc = JsonDocument.Parse(buffer.WrittenMemory);
        return new SceneComponentData(id, version, doc.RootElement);
    }

    public static bool HasCanonicalStringField(SceneComponentCodec codec)
    {
        if (codec == null) return false;
        foreach (var f in codec.Fields)
        {
            if (string.Equals(f.Key, CanonicalField, StringComparison.Ordinal) && f.Kind == FieldKind.String)
                return true;
        }
        return false;
    }

    private static bool IsLegacyAlias(string key)
    {
        foreach (string alias in LegacyAliases)
            if (string.Equals(key, alias, StringComparison.Ordinal)) return true;
        return false;
    }

    /// <summary>
    /// Creates or updates a `transform.parent` component record with canonical `"ParentId"`.
    /// Never guesses field names by ordinal position; preserves existing valid version and extra fields.
    /// </summary>
    public static SceneComponentData CreateOrUpdateParentComponent(
        Entity entity,
        string newParentId,
        SceneComponentRegistry registry = null)
    {
        string normParent = NormalizeParentId(newParentId);
        if (string.IsNullOrEmpty(normParent)) return null;

        var existing = entity?.FindComponent(ComponentId);
        var codec = registry?.Find(ComponentId);
        if (codec != null)
        {
            if (!HasCanonicalStringField(codec))
                throw new InvalidOperationException($"已注册的 '{ComponentId}' 组件缺少规范字符串字段 '{CanonicalField}'。");

            if (existing != null && existing.Version != codec.Version)
                throw new InvalidOperationException($"transform.parent 版本不符（v{existing.Version} / v{codec.Version}），禁止覆写降级。");

            using var valDoc = JsonDocument.Parse(JsonSerializer.Serialize(normParent));
            if (existing != null && existing.Version == codec.Version && existing.Data.ValueKind == JsonValueKind.Object)
            {
                // Strip any legacy alias keys before invoking strict codec.WithField so legacy-instanced entities never throw Unknown field.
                JsonElement baseData = existing.Data;
                bool hasLegacy = false;
                foreach (string alias in LegacyAliases)
                {
                    if (baseData.TryGetProperty(alias, out _)) { hasLegacy = true; break; }
                }
                if (hasLegacy)
                {
                    var sanitized = RewriteObjectWithCanonicalField(baseData, existing.Id, existing.Version, normParent);
                    baseData = sanitized.Data;
                }
                byte[] updated = codec.WithField(baseData, CanonicalField, valDoc.RootElement);
                return SceneComponentData.Create(codec, updated);
            }
            using var defDoc = JsonDocument.Parse(codec.DefaultData());
            byte[] created = codec.WithField(defDoc.RootElement, CanonicalField, valDoc.RootElement);
            return SceneComponentData.Create(codec, created);
        }

        // No registered codec: preserve existing version & extra fields while replacing legacy alias with canonical "ParentId".
        int version = existing?.Version ?? 1;
        var buffer = new ArrayBufferWriter<byte>();
        using (var writer = new Utf8JsonWriter(buffer))
        {
            writer.WriteStartObject();
            writer.WriteString(CanonicalField, normParent);
            if (existing != null && existing.Data.ValueKind == JsonValueKind.Object)
            {
                foreach (var prop in existing.Data.EnumerateObject())
                {
                    if (string.Equals(prop.Name, CanonicalField, StringComparison.Ordinal)) continue;
                    if (IsLegacyAlias(prop.Name)) continue;
                    prop.WriteTo(writer);
                }
            }
            writer.WriteEndObject();
        }
        using var doc = JsonDocument.Parse(buffer.WrittenMemory);
        return new SceneComponentData(ComponentId, version, doc.RootElement);
    }

    /// <summary>Checks whether setting entityId's parent to newParentId would create a self-reference or cycle.</summary>
    public static bool WouldCreateCycle(Scene scene, string entityId, string newParentId)
    {
        if (scene == null || string.IsNullOrEmpty(entityId)) return false;
        string normParent = NormalizeParentId(newParentId);
        if (string.IsNullOrEmpty(normParent)) return false;
        if (string.Equals(entityId, normParent, StringComparison.Ordinal)) return true;

        var visited = new HashSet<string>(StringComparer.Ordinal) { entityId };
        string cursor = normParent;
        while (!string.IsNullOrEmpty(cursor))
        {
            if (!visited.Add(cursor)) return true;
            var parentEntity = scene.FindEntity(cursor);
            if (parentEntity == null) return false;
            cursor = ReadParentId(parentEntity);
        }
        return false;
    }

    /// <summary>
    /// Single-pass O(N) iterative tree builder (3-color cycle detection, no per-entity ancestor re-walks).
    /// </summary>
    public static SceneHierarchySnapshot BuildHierarchySnapshot(Scene scene)
    {
        int count = scene?.Entities?.Count ?? 0;
        var roots = new List<Entity>();
        var childrenByParent = new Dictionary<string, List<Entity>>(StringComparer.Ordinal);
        var effectiveParent = new Dictionary<string, string>(count, StringComparer.Ordinal);
        var broken = new HashSet<string>(StringComparer.Ordinal);
        var cycles = new HashSet<string>(StringComparer.Ordinal);
        var conflicts = new HashSet<string>(StringComparer.Ordinal);
        if (count == 0)
            return new SceneHierarchySnapshot(roots, childrenByParent, effectiveParent, broken, cycles, conflicts);

        var entities = new List<Entity>(count);
        var rawParent = new List<string>(count);
        var indexById = new Dictionary<string, int>(count, StringComparer.Ordinal);

        for (int i = 0; i < count; ++i)
        {
            var e = scene.Entities[i];
            if (e == null || string.IsNullOrEmpty(e.Id) || indexById.ContainsKey(e.Id))
                continue;
            indexById.Add(e.Id, entities.Count);
            entities.Add(e);
            if (!TryReadParentId(e, out string pid, out _))
            {
                conflicts.Add(e.Id);
                rawParent.Add(string.Empty);
            }
            else
            {
                rawParent.Add(pid);
            }
        }

        int n = entities.Count;
        // 0=unvisited, 1=visiting, 2=resolved
        var visit = new byte[n];
        var chain = new List<int>();
        var chainPos = new Dictionary<int, int>();

        for (int start = 0; start < n; ++start)
        {
            if (visit[start] == 2) continue;
            chain.Clear();
            chainPos.Clear();
            int cur = start;

            while (true)
            {
                chainPos[cur] = chain.Count;
                chain.Add(cur);
                visit[cur] = 1;

                string pid = rawParent[cur];
                if (string.IsNullOrEmpty(pid))
                    break;
                if (string.Equals(pid, entities[cur].Id, StringComparison.Ordinal))
                {
                    cycles.Add(entities[cur].Id);
                    rawParent[cur] = string.Empty;
                    break;
                }
                if (!indexById.TryGetValue(pid, out int pIdx))
                {
                    broken.Add(entities[cur].Id);
                    rawParent[cur] = string.Empty;
                    break;
                }
                if (visit[pIdx] == 2)
                    break;
                if (visit[pIdx] == 1)
                {
                    // Break cycle edge at cur -> pIdx and mark all nodes in the cycle
                    int cycleStart = chainPos[pIdx];
                    for (int c = cycleStart; c < chain.Count; ++c)
                        cycles.Add(entities[chain[c]].Id);
                    rawParent[cur] = string.Empty;
                    break;
                }
                cur = pIdx;
            }

            foreach (int idx in chain)
                visit[idx] = 2;
        }

        // Preserve original scene.Entities order for both roots and sibling lists!
        for (int i = 0; i < n; ++i)
        {
            var e = entities[i];
            string pid = rawParent[i];
            if (string.IsNullOrEmpty(pid))
            {
                roots.Add(e);
            }
            else
            {
                effectiveParent[e.Id] = pid;
                if (!childrenByParent.TryGetValue(pid, out var list))
                {
                    list = new List<Entity>();
                    childrenByParent.Add(pid, list);
                }
                list.Add(e);
            }
        }

        return new SceneHierarchySnapshot(roots, childrenByParent, effectiveParent, broken, cycles, conflicts);
    }
}
