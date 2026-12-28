using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text.Json;
using Scripting.Generated.Bindings.ImguiDisplay;
using Scripting.Managed.Assets;

namespace Scripting.Managed.Editor;

// A browser request cannot itself assign a value. Only the matching release frame may consume it.
internal sealed class ReferenceDrag
{
    private long serial;
    private string root, target, path, ticket;
    private long sequence;
    private EditorClient client;
    internal bool Armed { get; private set; }

    internal string Frame(long input, string currentRoot, string currentTarget)
    {
        if (input == serial && input > 0 && currentRoot == root && currentTarget == target) return null;
        string drop = Armed && input == -serial && input < 0 && currentRoot == root &&
            currentTarget == target && client is { Closed: false } ? path : null;
        Armed = false;
        ticket = path = null;
        client = null;
        // A change of target during a held gesture invalidates even a delayed start.
        if (input > 0 && Math.Abs(serial) == input) serial = -input;
        else serial = input > 0 ? input : 0;
        root = currentRoot;
        target = currentTarget;
        return drop;
    }

    internal string Request(EditorClient sender, string project, string source, string gesture, string echo)
    {
        if (serial <= 0 || target == null || root == null || project != root || sender.Closed ||
            !long.TryParse(gesture, NumberStyles.None, CultureInfo.InvariantCulture, out var id) || id <= 0)
            throw new InvalidOperationException("拖动已失效");
        if (echo == null)
        {
            if (id <= sender.LastGesture || ticket != null) throw new InvalidOperationException("重复按压");
            sender.LastGesture = sequence = id;
            client = sender;
            path = source;
            return ticket = Guid.NewGuid().ToString("N");
        }
        if (sender != client || echo != ticket || id != sequence || path != source || Armed)
            throw new InvalidOperationException("过期的拖动确认");
        Armed = true;
        return ticket;
    }
}

internal sealed class ReferenceFields
{
    internal readonly ReferenceDrag Drag = new();
    private string root, target, drop, picker, errorField;
    private IReadOnlyList<string> choices;
    private readonly Dictionary<string, (string Key, string Error)> diagnostics = new();
    internal string Error { get; private set; }
    internal long Changes { get; private set; }
    internal string Status { get; private set; }
    internal string LastValue { get; private set; }
    internal bool Hovered { get; private set; }

    internal void Invalidate() => diagnostics.Clear();

    internal void Begin(IImGui ui, string contentRoot, string identity)
    {
        if (root != contentRoot || target != identity)
        {
            root = contentRoot;
            target = identity;
            diagnostics.Clear();
            picker = errorField = Error = LastValue = null;
            choices = null;
        }
        Status = null;
        Hovered = false;
        drop = Drag.Frame(ui?.EmbeddedPress() ?? 0, root, target);
    }

    private static (string Key, string Guid) ParseRefJson(JsonElement current)
    {
        if (current.ValueKind == JsonValueKind.Null) return (null, null);
        if (current.ValueKind == JsonValueKind.String) return (current.GetString(), null);
        if (current.ValueKind == JsonValueKind.Object)
        {
            string k = current.TryGetProperty("path", out var p) && p.ValueKind == JsonValueKind.String ? p.GetString() : null;
            string g = current.TryGetProperty("guid", out var ge) && ge.ValueKind == JsonValueKind.String ? ge.GetString() : null;
            return (k, g);
        }
        return (null, null);
    }

    internal void Draw(IImGui ui, string id, string name, string expected, JsonElement current, Action<JsonElement> set, bool allowSame = false)
    {
        var db = AssetDatabase.Current;
        var (key, guid) = ParseRefJson(current);
        string displayKey = key ?? guid;
        LastValue = displayKey ?? "-";
        void Assign(string value)
        {
            try
            {
                string targetGuid = null;
                if (value != null)
                {
                    db.ValidateReference(root, value, expected);
                    if (AssetIdentityIndex.Build(root).TryGetGuid(value, out string foundGuid))
                        targetGuid = foundGuid;
                }
                if (key != value || guid != targetGuid || allowSame)
                {
                    string json = value == null
                        ? "null"
                        : targetGuid != null
                            ? "{\"guid\":\"" + JsonEncodedText.Encode(targetGuid) + "\",\"path\":\"" + JsonEncodedText.Encode(value) + "\"}"
                            : "\"" + JsonEncodedText.Encode(value) + "\"";
                    set(InspectorFields.JsonDocumentValue(json));
                    LastValue = value ?? "-";
                    ++Changes;
                }
                Error = picker = null;
                diagnostics.Remove(id);
            }
            catch (Exception ex) { errorField = id; Error = ex.Message; }
        }

        bool open = ui.Button(InspectorFields.Caption(name) + " · 选择##pick:" + id);
        if (ui.ItemHovered())
        {
            Hovered = true;
            if (drop != null)
            {
                string source = drop;
                drop = null;
                Assign(source);
                open = false;
            }
        }
        ui.SameLine();
        if (ui.Button("清空##clear:" + id)) Assign(null);
        ui.TextWrapped(displayKey ?? "未指定");
        if (open)
        {
            try
            {
                picker = picker == id ? null : id;
                if (picker != null) choices = db.ReferenceChoices(root, expected);
                Error = null;
                diagnostics.Remove(id);
            }
            catch (Exception ex) { picker = null; Error = ex.Message; errorField = id; }
        }
        if (picker == id)
        {
            if (choices.Count == 0) ui.TextWrapped("没有可用的 " + expected);
            for (int i = 0; i < choices.Count; i++)
                if (ui.Selectable(InspectorFields.Caption(choices[i]) + "##option:" + id + ":" + i, choices[i] == key))
                {
                    Assign(choices[i]);
                    break;
                }
        }

        if (displayKey != null)
        {
            string cacheKey = (guid ?? string.Empty) + "|" + (key ?? string.Empty);
            if (!diagnostics.TryGetValue(id, out var status) || status.Key != cacheKey)
            {
                try { db.ValidateReference(root, key, expected, guid); status = (cacheKey, null); }
                catch (Exception ex) { status = (cacheKey, ex.Message); }
                diagnostics[id] = status;
            }
            if (status.Error != null)
            {
                Status = status.Error;
                ui.TextWrapped(key != null && Status.EndsWith(" " + key, StringComparison.Ordinal) ?
                    Status[..^(key.Length + 1)] : Status);
            }
        }
        if (Error != null && errorField == id) ui.TextWrapped(Error);
    }
}
