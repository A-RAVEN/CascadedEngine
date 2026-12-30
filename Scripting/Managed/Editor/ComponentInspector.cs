using System;
using System.Collections.Generic;
using System.Linq;
using System.Text.Json;
using Scripting.Generated.Bindings.ImguiDisplay;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;
using static Scripting.Managed.Editor.InspectorFields;

namespace Scripting.Managed.Editor;

internal sealed class ComponentInspector
{
    private readonly InspectorFields fields = new();
    private string expanded;
    private bool adding;
    private (int Document, string Entity, long Script)? target;
    private long epoch;

    internal void Reset()
    {
        target = null;
        adding = false;
        expanded = null;
        fields.Reset();
        ++epoch;
    }

    internal static bool IsManagedByDedicatedSection(string componentId) =>
        string.Equals(componentId, SceneParentLinks.ComponentId, StringComparison.Ordinal);

    internal static string Unavailable(SceneComponentData record, SceneComponentRegistry registry)
    {
        var codec = registry?.Find(record.Id);
        if (codec == null) return $"缺少类型 · v{record.Version}";
        if (codec.Version != record.Version) return $"版本不符 · v{record.Version} / v{codec.Version}";
        if (string.Equals(record.Id, SceneParentLinks.ComponentId, StringComparison.Ordinal) &&
            !SceneParentLinks.TryReadParentIdFromJson(record.Data, string.Empty, out _, out string conflict))
        {
            return conflict;
        }
        return null;
    }

    internal static void DrawReadOnly(IImGui ui, Entity entity)
    {
        if (entity?.Components.Count is not > 0) return;
        ui.Text("试玩中 · 组件只读");
        foreach (var record in entity.Components)
        {
            ui.SeparatorText(Caption(record.Id));
            string reason = Unavailable(record, SceneComponentRegistry.Active);
            if (reason != null) ui.Text(reason);
            else foreach (var field in record.Data.EnumerateObject())
                ui.Text(field.Name + "  " + field.Value);
        }
    }

    internal void Draw(
        IImGui ui,
        Entity entity,
        int document,
        string root,
        ref bool dirty,
        Func<SceneModel> getScene = null,
        Action onUndoApplied = null,
        Action<string, IReadOnlyList<IUndoOperation>> recordTransaction = null)
    {
        var registry = SceneComponentRegistry.Active;
        var current = (document, entity.Id, GameAssembly.Instance);
        if (target != current)
        {
            Reset();
            target = current;
        }
        if (registry?.Items.Count is not > 0 && entity.Components.Count == 0) return;
        string scope = $"##{epoch}:{document}:{current.Instance}:{Key(entity.Id)}:";
        ui.SeparatorText("组件");
        if (registry?.Items.Count > 0)
        {
            if (ui.Button((adding ? "取消添加" : "添加组件") + scope + "add")) adding = !adding;
            if (adding)
            {
                bool any = false;
                foreach (var option in registry.Items.OrderBy(c => c.Id, StringComparer.Ordinal))
                {
                    if (IsManagedByDedicatedSection(option.Id) || registry.Grouped(option.Id) || entity.Components.Any(r => r.Id == option.Id)) continue;
                    any = true;
                    if (!ui.Selectable(Caption(option.Id) + scope + "add:" + Key(option.Id), false)) continue;
                    string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
                    entity.AddDefaultComponent(option.Id, registry);
                    SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Component(option.Id));
                    if (recordTransaction != null && getScene != null)
                    {
                        var afterRec = entity.FindComponent(option.Id);
                        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
                        recordTransaction("添加组件", new IUndoOperation[]
                        {
                            new ComponentDeltaOp(getScene, onUndoApplied, entity.Id, option.Id, null, beforeOv, afterRec, afterOv)
                        });
                    }
                    dirty = true;
                    adding = false;
                    expanded = option.Id;
                    fields.Reset();
                    return;
                }
                if (!any) ui.Text("已全部添加");
                return;
            }
        }
        foreach (var record in entity.Components)
        {
            string reason = Unavailable(record, registry);
            if (reason != null)
            {
                ui.TextWrapped(record.Id);
                ui.Text(reason);
                continue;
            }
            if (IsManagedByDedicatedSection(record.Id) || registry.Grouped(record.Id)) continue;
            string id = scope + Key(record.Id);
            if (ui.Button(Caption(record.Id) + id + ":toggle"))
            {
                expanded = expanded == record.Id ? null : record.Id;
                ImGuiEditorShell.References.Invalidate();
                fields.Reset();
            }
            if (expanded != record.Id) continue;
            foreach (var field in registry.Find(record.Id).Fields)
            {
                var beforeRec = entity.FindComponent(record.Id);
                string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
                if (DrawField(ui, entity, registry, record, field, id + ":" + Key(field.Key)))
                {
                    SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Component(record.Id));
                    if (recordTransaction != null && getScene != null)
                    {
                        var afterRec = entity.FindComponent(record.Id);
                        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
                        recordTransaction("修改组件", new IUndoOperation[]
                        {
                            new ComponentDeltaOp(getScene, onUndoApplied, entity.Id, record.Id, beforeRec, beforeOv, afterRec, afterOv)
                        });
                    }
                    dirty = true;
                }
            }
            if (ui.Button("移除" + id + ":remove"))
            {
                var beforeRec = entity.FindComponent(record.Id);
                string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
                if (entity.RemoveComponent(record.Id, registry))
                {
                    SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.ComponentRemoved(record.Id));
                    if (recordTransaction != null && getScene != null)
                    {
                        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
                        recordTransaction("移除组件", new IUndoOperation[]
                        {
                            new ComponentDeltaOp(getScene, onUndoApplied, entity.Id, record.Id, beforeRec, beforeOv, null, afterOv)
                        });
                    }
                    dirty = true;
                }
                expanded = null;
                fields.Reset();
                ++epoch;
                return;
            }
        }
        if (registry == null) return;
        foreach (var group in registry.ReferenceGroups)
        {
            ui.SeparatorText(Caption(group.Label));
            var records = entity.Components.Where(r => group.Contains(r.Id)).ToArray();
            if (records.Any(r => !r.Available(registry))) { ui.Text("包含不兼容的记录 · 只读"); continue; }
            if (records.Length > 1) ui.Text("引用冲突 · 请保留一项");
            var beforeMap = records.ToDictionary(r => r.Id, r => r, StringComparer.Ordinal);
            var beforeIds = beforeMap.Keys.ToHashSet(StringComparer.Ordinal);
            string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
            foreach (var option in group.Options)
            {
                var record = records.FirstOrDefault(r => r.Id == option.Codec.Id);
                var value = record == null ? JsonDocumentValue("null") : record.Data.GetProperty(option.Field.Key);
                bool changed = false;
                ImGuiEditorShell.References.Draw(ui, scope + Key(option.Codec.Id), option.Label,
                    option.Field.ReferenceType, value, next => changed = entity.AssignReference(group, option, root, next),
                    records.Length > 1 || record != null && value.ValueKind == JsonValueKind.Null);
                if (changed)
                {
                    var afterMap = entity.Components
                        .Where(r => group.Contains(r.Id))
                        .ToDictionary(r => r.Id, r => r, StringComparer.Ordinal);
                    if (entity.SceneInstance != null)
                    {
                        var afterIds = afterMap.Keys.ToHashSet(StringComparer.Ordinal);
                        foreach (string removedId in beforeIds)
                        {
                            if (!afterIds.Contains(removedId))
                                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.ComponentRemoved(removedId));
                        }
                        foreach (string activeId in afterIds)
                            SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Component(activeId));
                    }
                    if (recordTransaction != null && getScene != null)
                    {
                        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
                        var allIds = beforeMap.Keys.Union(afterMap.Keys, StringComparer.Ordinal).OrderBy(k => k, StringComparer.Ordinal);
                        var ops = new List<IUndoOperation>();
                        foreach (string cid in allIds)
                        {
                            beforeMap.TryGetValue(cid, out var bRec);
                            afterMap.TryGetValue(cid, out var aRec);
                            ops.Add(new ComponentDeltaOp(getScene, onUndoApplied, entity.Id, cid, bRec, beforeOv, aRec, afterOv));
                        }
                        if (ops.Count > 0) recordTransaction("修改引用", ops);
                    }
                    dirty = true;
                    ImGuiEditorShell.References.Invalidate();
                    return;
                }
            }
        }
    }

    private bool DrawField(IImGui ui, Entity entity, SceneComponentRegistry registry, SceneComponentData record,
        FieldDescription field, string id)
    {
        bool changed = false;
        string name = field.Key;
        var data = record.Data.GetProperty(name);
        void Write(JsonElement value) => changed |= entity.SetComponentField(record.Id, name, value, registry);
        switch (field.Kind)
        {
            case FieldKind.Reference:
                ImGuiEditorShell.References.Draw(ui, id, name, field.ReferenceType, data, Write);
                break;
            case FieldKind.Boolean:
                bool value = data.GetBoolean();
                if (ui.Checkbox(name + id, value) != value) Write(JsonDocumentValue(value ? "false" : "true"));
                break;
            case FieldKind.String:
                if (ui.InputTextOnEnter(name + id, data.GetString() ?? ""))
                    Write(JsonDocumentValue("\"" + JsonEncodedText.Encode(ui.AcceptedText()) + "\""));
                break;
            case FieldKind.Enum:
                fields.Choice(ui, id, name, data.GetString(), field.Options, selected =>
                    Write(JsonDocumentValue("\"" + JsonEncodedText.Encode(selected) + "\"")));
                break;
            case FieldKind.Int32:
            case FieldKind.Single:
                fields.Number(ui, id, name, data, field.Kind == FieldKind.Int32, Write);
                break;
            case FieldKind.Vector3:
                for (int axis = 0; axis < 3; ++axis)
                    fields.Number(ui, id + axis, name + "." + "XYZ"[axis], data[axis], false, number =>
                    {
                        string At(int i) => (i == axis ? number : data[i]).GetRawText();
                        Write(JsonDocumentValue($"[{At(0)},{At(1)},{At(2)}]"));
                    });
                break;
            default: throw new InvalidOperationException($"Unsupported field {name}.");
        }
        if (changed) ImGuiEditorShell.References.Invalidate();
        return changed;
    }
}
