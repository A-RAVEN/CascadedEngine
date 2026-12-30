using System;
using System.Collections.Generic;
using System.Linq;
using System.Text.Json;
using Scripting.Generated.Bindings.ImguiDisplay;
using Scripting.Managed.Scene;
using SceneModel = Scripting.Managed.Scene.Scene;
using static Scripting.Managed.Editor.InspectorFields;

namespace Scripting.Managed.Editor;

/// <summary>
/// Inspector section for attaching, toggling, editing, and removing <see cref="EntityBehavior"/> scripts (SCRIPT-01).
/// Holds zero reflection/game-assembly references across frames and records pure-data <see cref="ScriptDeltaOp"/> steps.
/// </summary>
internal sealed class ScriptInspector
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

    internal static void DrawReadOnly(IImGui ui, Entity entity)
    {
        if (entity?.Scripts.Count is not > 0) return;
        ui.Text("试玩中 · 脚本只读");
        var registry = EntityBehaviorRegistry.Active;
        foreach (var record in entity.Scripts)
        {
            var desc = registry?.Find(record.Id);
            ui.SeparatorText(Caption(desc?.DisplayName ?? record.Id));
            ui.Text(record.Enabled ? "状态：启用" : "状态：禁用");
            if (desc == null)
            {
                ui.Text("缺少脚本类型 · 只读");
            }
            else
            {
                foreach (var field in desc.Fields)
                {
                    var val = ResolveFieldJson(record, field);
                    ui.Text(field.DisplayName + "  " + val);
                }
            }
        }
    }

    internal void Draw(
        IImGui ui,
        Entity entity,
        int document,
        ref bool dirty,
        Func<SceneModel> getScene = null,
        Action onUndoApplied = null,
        Action<string, IReadOnlyList<IUndoOperation>> recordTransaction = null)
    {
        var registry = EntityBehaviorRegistry.Active;
        var current = (document, entity.Id, GameAssembly.Instance);
        if (target != current)
        {
            Reset();
            target = current;
        }
        if (registry?.Items.Count is not > 0 && entity.Scripts.Count == 0) return;

        string scope = $"##scr:{epoch}:{document}:{current.Instance}:{Key(entity.Id)}:";
        ui.SeparatorText("脚本");

        if (registry?.Items.Count > 0)
        {
            if (ui.Button((adding ? "取消添加" : "+ 添加脚本") + scope + "add"))
                adding = !adding;
            if (adding)
            {
                bool any = false;
                foreach (var option in registry.Items.OrderBy(d => d.Id, StringComparer.Ordinal))
                {
                    if (entity.FindScript(option.Id) != null) continue;
                    any = true;
                    string label = option.DisplayName == option.Id
                        ? option.Id
                        : $"{option.DisplayName} ({option.Id})";
                    if (!ui.Selectable(Caption(label) + scope + "add:" + Key(option.Id), false))
                        continue;

                    string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
                    var afterRec = option.CreateDefaultData(enabled: true);
                    entity.SetRawScript(option.Id, afterRec);
                    SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Script(option.Id));
                    if (recordTransaction != null && getScene != null)
                    {
                        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
                        recordTransaction("添加脚本", new IUndoOperation[]
                        {
                            new ScriptDeltaOp(getScene, onUndoApplied, entity.Id, option.Id, null, beforeOv, afterRec, afterOv)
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

        // Snapshot iteration list because mutations replace entity.Scripts cleanly.
        var scripts = entity.Scripts;
        for (int i = 0; i < scripts.Count; ++i)
        {
            var record = scripts[i];
            var desc = registry?.Find(record.Id);
            if (desc == null)
            {
                ui.TextWrapped(record.Id);
                ui.Text("缺少脚本类型 · 只读");
                continue;
            }

            string id = scope + Key(record.Id);
            string header = desc.DisplayName + (record.Enabled ? "" : " (禁用)");
            if (ui.Button(Caption(header) + id + ":toggle"))
            {
                expanded = expanded == record.Id ? null : record.Id;
                fields.Reset();
            }
            if (expanded != record.Id) continue;

            bool nextEnabled = ui.Checkbox("启用" + id + ":enabled", record.Enabled);
            if (nextEnabled != record.Enabled)
            {
                string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
                var afterRec = record.WithEnabled(nextEnabled);
                entity.SetRawScript(record.Id, afterRec);
                SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Script(record.Id));
                if (recordTransaction != null && getScene != null)
                {
                    string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
                    recordTransaction("切换脚本启用", new IUndoOperation[]
                    {
                        new ScriptDeltaOp(getScene, onUndoApplied, entity.Id, record.Id, record, beforeOv, afterRec, afterOv)
                    });
                }
                dirty = true;
                record = afterRec;
            }

            foreach (var field in desc.Fields)
            {
                var beforeRec = entity.FindScript(record.Id) ?? record;
                string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
                if (DrawField(ui, entity, beforeRec, field, id + ":" + Key(field.Key)))
                {
                    var afterRec = entity.FindScript(record.Id);
                    SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.Script(record.Id));
                    if (recordTransaction != null && getScene != null)
                    {
                        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
                        recordTransaction("修改脚本参数", new IUndoOperation[]
                        {
                            new ScriptDeltaOp(getScene, onUndoApplied, entity.Id, record.Id, beforeRec, beforeOv, afterRec, afterOv)
                        });
                    }
                    dirty = true;
                    record = afterRec ?? record;
                }
            }

            if (ui.Button("移除" + id + ":remove"))
            {
                var beforeRec = entity.FindScript(record.Id) ?? record;
                string[] beforeOv = SceneUndoHelpers.SnapshotOverrides(entity);
                if (entity.RemoveScript(record.Id))
                {
                    SceneInstancing.MarkOverride(entity, SceneInstanceOverrides.ScriptRemoved(record.Id));
                    if (recordTransaction != null && getScene != null)
                    {
                        string[] afterOv = SceneUndoHelpers.SnapshotOverrides(entity);
                        recordTransaction("移除脚本", new IUndoOperation[]
                        {
                            new ScriptDeltaOp(getScene, onUndoApplied, entity.Id, record.Id, beforeRec, beforeOv, null, afterOv)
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
    }

    private bool DrawField(
        IImGui ui,
        Entity entity,
        EntityScriptData record,
        EntityScriptFieldDescriptor field,
        string id)
    {
        bool changed = false;
        string label = field.DisplayName;
        var data = ResolveFieldJson(record, field);
        void Write(JsonElement nextVal)
        {
            var updated = record.WithField(field.Key, nextVal);
            if (!string.Equals(updated.Fields.GetRawText(), record.Fields.GetRawText(), StringComparison.Ordinal))
            {
                entity.SetRawScript(record.Id, updated);
                changed = true;
            }
        }

        switch (field.Kind)
        {
            case FieldKind.Boolean:
            {
                bool value = data.ValueKind == JsonValueKind.True;
                if (ui.Checkbox(Caption(label) + id, value) != value)
                    Write(JsonDocumentValue(value ? "false" : "true"));
                break;
            }
            case FieldKind.String:
            {
                string current = data.ValueKind == JsonValueKind.String ? (data.GetString() ?? "") : "";
                if (ui.InputTextOnEnter(Caption(label) + id, current))
                    Write(JsonDocumentValue("\"" + JsonEncodedText.Encode(ui.AcceptedText()) + "\""));
                break;
            }
            case FieldKind.Enum:
            {
                string current = data.ValueKind == JsonValueKind.String
                    ? (data.GetString() ?? "")
                    : (field.Options.Count > 0 ? field.Options[0] : "");
                fields.Choice(ui, id, label, current, field.Options, selected =>
                    Write(JsonDocumentValue("\"" + JsonEncodedText.Encode(selected) + "\"")));
                break;
            }
            case FieldKind.Int32:
            case FieldKind.Single:
                fields.Number(ui, id, label, data, field.Kind == FieldKind.Int32, Write);
                break;
            case FieldKind.Vector3:
                for (int axis = 0; axis < 3; ++axis)
                {
                    int capturedAxis = axis;
                    fields.Number(ui, id + axis, label + "." + "XYZ"[axis], data[axis], false, number =>
                    {
                        string At(int idx) => (idx == capturedAxis ? number : data[idx]).GetRawText();
                        Write(JsonDocumentValue($"[{At(0)},{At(1)},{At(2)}]"));
                    });
                }
                break;
            default:
                throw new InvalidOperationException($"Unsupported script field kind {field.Kind} for '{field.Key}'.");
        }
        return changed;
    }

    private static JsonElement ResolveFieldJson(EntityScriptData record, EntityScriptFieldDescriptor field)
    {
        if (record.Fields.TryGetProperty(field.Key, out var existing) && field.TryReadFromJson(existing, out _))
            return existing;
        return field.DefaultValue;
    }
}
