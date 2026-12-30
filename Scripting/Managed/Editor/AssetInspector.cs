using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.Json;
using Scripting.Generated.Bindings.ImguiDisplay;
using Scripting.Managed.Assets;
using static Scripting.Managed.Assets.AssetDatabase;
using static Scripting.Managed.Editor.InspectorFields;

namespace Scripting.Managed.Editor;

internal sealed class AssetInspector
{
    internal delegate bool ReloadInPlaceDelegate(string relativeKey, out string error);

    private readonly Dictionary<string, IAssetInspectorDocument> documents = new(
        OperatingSystem.IsWindows() ? StringComparer.OrdinalIgnoreCase : StringComparer.Ordinal);
    private readonly Func<string, string, IAssetInspectorDocument> openDocument;
    private readonly ReloadInPlaceDelegate reloadInPlace;
    private readonly InspectorFields fields = new();
    private IAssetInspectorDocument active;
    private string unavailable, error;
    private bool closing, suppressContinuous;

    internal AssetInspector()
        : this(
            (root, key) => AssetDatabase.Current.OpenDocument(root, key),
            DefaultReloadInPlace)
    {
    }

    internal AssetInspector(
        Func<string, string, IAssetInspectorDocument> openDocument,
        ReloadInPlaceDelegate reloadInPlace)
    {
        this.openDocument = openDocument ?? throw new ArgumentNullException(nameof(openDocument));
        this.reloadInPlace = reloadInPlace ?? throw new ArgumentNullException(nameof(reloadInPlace));
    }

    private static bool DefaultReloadInPlace(string relativeKey, out string error)
    {
        error = null;
        if (!AssetDatabase.TryGetCurrent(out var db))
            return false;
        return db.TryReloadGameAssetInPlace(relativeKey, out error);
    }
    internal int UndoCount => active?.UndoCount ?? 0;
    internal int RedoCount => active?.RedoCount ?? 0;
    internal string Adjusting => active?.ContinuousField ?? "-";

    internal void CancelInteraction()
    {
        if (active?.ContinuousField == null) return;
        active.EndContinuous(true);
        suppressContinuous = true;
        Reset();
    }

    internal bool TryUndo()
    {
        if (active == null || closing) return false;
        try
        {
            CancelInteraction();
            if (!active.Undo()) return false;
            Reset();
            return true;
        }
        catch (Exception ex)
        {
            error = ex.Message;
            return false;
        }
    }

    internal bool TryRedo()
    {
        if (active == null || closing) return false;
        try
        {
            CancelInteraction();
            if (!active.Redo()) return false;
            Reset();
            return true;
        }
        catch (Exception ex)
        {
            error = ex.Message;
            return false;
        }
    }

    internal bool TrySave()
    {
        if (active == null || closing) return false;
        try
        {
            CancelInteraction();
            if (!active.Dirty) return false;
            active.Save();
            Reset();
            return true;
        }
        catch (Exception ex)
        {
            error = ex.Message;
            return false;
        }
    }
    private long epoch, script;
    internal string Selection => active?.Key ?? unavailable ?? "-";
    internal string Root => active?.Root;
    internal long Epoch => epoch;
    internal bool Dirty => active?.Dirty == true;
    internal long Revision => active?.Revision ?? 0;
    internal string Error => error ?? "-";

    private void Reset()
    {
        fields.Reset();
        error = null;
        closing = false;
        script = GameAssembly.Instance;
        ++epoch;
    }

    internal void Deselect()
    {
        CancelInteraction();
        Reset();
        active = null;
        unavailable = null;
    }

    internal string Select(string root, string key)
    {
        Deselect();
        try
        {
            string path = AuthoringPath(root, key);
            if (!documents.TryGetValue(path, out var document))
            {
                document = openDocument(root, key);
                documents.Add(path, document);
            }
            else if (!document.Dirty && document.UndoCount == 0 && document.RedoCount == 0)
            {
                document.Close();
                documents.Remove(path);
                document = openDocument(root, key);
                documents.Add(path, document);
            }
            active = document;
            return document.TypeId;
        }
        catch (Exception ex)
        {
            unavailable = key;
            error = ex.Message;
            throw;
        }
    }

    private void Close(bool discard)
    {
        active.Close(discard);
        documents.Remove(AuthoringPath(active.Root, active.Key));
        Deselect();
    }

    internal void Shutdown()
    {
        foreach (var doc in documents.Values)
            try { doc.Close(true); }
            catch (Exception ex) { EngineLog.Write("关闭资产 " + doc.Key + " " + ex.Message); }
        documents.Clear();
        Deselect();
    }

    internal bool HasOpenDocumentForKey(string relativeKey)
    {
        if (string.IsNullOrWhiteSpace(relativeKey)) return false;
        var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
        foreach (var doc in documents.Values)
            if (string.Equals(doc.Key, relativeKey, cmp)) return true;
        return false;
    }

    /// <summary>
    /// 外部磁盘修改 [GameAsset] 时的安全热重载：遍历全量 documents（含非激活页签），
    /// 脏文档或连续拖拽中一律跳过并保留未保存修改；干净文档解除占用后原地重载并按需重选刷新 UI。
    /// </summary>
    internal bool TryReloadExternal(string assetRoot, string relativeKey, out bool skippedDirty, out string diagnostic)
    {
        skippedDirty = false;
        diagnostic = null;
        if (string.IsNullOrWhiteSpace(relativeKey)) return false;
        var cmp = OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;

        string matchedPath = null;
        IAssetInspectorDocument matchedDoc = null;
        foreach (var kv in documents)
        {
            if (string.Equals(kv.Value.Key, relativeKey, cmp))
            {
                matchedPath = kv.Key;
                matchedDoc = kv.Value;
                break;
            }
        }

        if (matchedDoc != null)
        {
            if (matchedDoc.Dirty || matchedDoc.ContinuousField != null)
            {
                skippedDirty = true;
                diagnostic = $"外部修改了 {relativeKey}，但该资产在 Inspector 中有未保存修改，已保留当前编辑内容";
                return false;
            }

            string effectiveRoot = matchedDoc.Root ?? assetRoot;
            string fullPath;
            try
            {
                fullPath = AuthoringPath(effectiveRoot, relativeKey);
            }
            catch (Exception ex)
            {
                diagnostic = $"重载 {relativeKey} 失败：{ex.Message}";
                return false;
            }

            // 先校验磁盘上的外部文件是否可合法解码；损坏时原样保留当前打开的文档与内存载荷，不破坏编辑面板。
            if (!AssetDatabase.TryValidateExternalGameAssetFile(fullPath, relativeKey, matchedDoc.TypeId, out string validateErr))
            {
                diagnostic = $"外部修改的 {relativeKey} 格式无效，已保留当前资产：{validateErr}";
                return false;
            }

            bool wasActive = ReferenceEquals(active, matchedDoc);
            try
            {
                matchedDoc.ReleaseForExternalReload();
            }
            catch (Exception ex)
            {
                diagnostic = $"释放干净文档 {relativeKey} 失败：{ex.Message}";
                return false;
            }

            documents.Remove(matchedPath);
            if (wasActive) active = null;

            bool reloaded;
            string err;
            try
            {
                reloaded = reloadInPlace(relativeKey, out err);
            }
            catch (Exception ex)
            {
                reloaded = false;
                err = ex.Message;
            }

            if (wasActive)
            {
                try
                {
                    Select(effectiveRoot, relativeKey);
                }
                catch (Exception ex)
                {
                    diagnostic = $"刷新 Inspector 失败（{relativeKey}）：{ex.Message}";
                    return false;
                }
            }
            if (!reloaded && !string.IsNullOrEmpty(err))
            {
                diagnostic = $"重载 {relativeKey} 失败：{err}";
                return false;
            }
            return true;
        }

        try
        {
            if (reloadInPlace(relativeKey, out string reloadErr))
                return true;
            if (!string.IsNullOrEmpty(reloadErr))
                diagnostic = $"重载 {relativeKey} 失败：{reloadErr}";
        }
        catch (Exception ex)
        {
            diagnostic = $"重载 {relativeKey} 失败：{ex.Message}";
        }
        return false;
    }

    // The caller keeps scene selection, play controls and document changes on the same owner.
    internal bool Draw(IImGui ui, EditorScenePlay play)
    {
        if (active == null && unavailable == null) return false;
        if (active != null && script != GameAssembly.Instance)
        {
            suppressContinuous = ui.PrimaryDown();
            Reset();
        }
        if (!ui.PrimaryDown()) suppressContinuous = false;
        bool Command(string label) => ui.Button(label + "##asset:" + epoch);
        ui.Text(Path.GetFileName(Selection) + (Dirty ? " *" : ""));
        try
        {
            if (play.Busy || ui.InteractionCancelled()) CancelInteraction();
            if (play.Busy)
            {
                if (Command("停止")) play.RequestStop();
                ui.Text("试玩中 · 只读");
                if (active != null)
                    foreach (var field in active.Codec.Fields)
                        if (field.Kind is not (AssetFieldKind.Object or AssetFieldKind.Collection) &&
                            TryRead(active.Data, field.Key, out var data))
                            ui.TextWrapped(field.Key + "  " + data);
            }
            else if (active == null)
            {
                ui.Text("只读");
                if (Command("关闭")) Deselect();
            }
            else if (closing)
            {
                ui.Text("未保存的修改");
                if (Command("保存并关闭")) { active.Save(); Close(false); }
                else if (Command("放弃并关闭")) Close(true);
                else if (Command("取消")) Reset();
            }
            else
            {
                if (Command("保存")) { active.Save(); Reset(); }
                ui.SameLine();
                if (Command("恢复")) { active.Restore(); Reset(); }
                ui.SameLine();
                if (Command("关闭"))
                {
                    if (Dirty) closing = true;
                    else Close(false);
                    return true;
                }
                if (Command("撤销")) { active.Undo(); Reset(); }
                ui.SameLine();
                if (Command("重做")) { active.Redo(); Reset(); }
                ui.SameLine();
                ui.Text($"{UndoCount} / {RedoCount}");
                if (error != null) ui.TextWrapped(error);
                ui.SeparatorText(active.TypeId);
                foreach (var field in active.Codec.Fields)
                    if (TryRead(active.Data, field.Key, out var value))
                        DrawField(ui, field, value);
            }
        }
        catch (Exception ex) { error = ex.Message; }
        if (error != null && (active == null || closing || play.Busy)) ui.TextWrapped(error);
        return true;
    }

    private static bool TryRead(JsonElement data, string key, out JsonElement value)
    {
        value = data;
        foreach (string part in key.Split('.'))
            if (value.ValueKind != JsonValueKind.Object || !value.TryGetProperty(part, out value)) return false;
        return true;
    }

    private void DrawField(IImGui ui, AssetField field, JsonElement value)
    {
        long ticket = epoch;
        var document = active;
        string name = field.Key, id = ticket + ":" + Key(name);
        void Set(JsonElement candidate)
        {
            if (ticket != epoch || active != document || script != GameAssembly.Instance)
                throw new InvalidOperationException("资产选择已过期");
            if (document.SetField(name, candidate)) ImGuiEditorShell.References.Invalidate();
            error = null;
        }
        void Scalar(string json) => Set(JsonDocumentValue(json));
        void Adjust(string json)
        {
            if (suppressContinuous) return;
            bool held = ui.ItemActive() && ui.PrimaryDown();
            if (json != null)
            {
                if (ticket != epoch || active != document || script != GameAssembly.Instance)
                    throw new InvalidOperationException("资产选择已过期");
                document.PreviewField(name, JsonDocumentValue(json));
                error = null;
            }
            if (!held && document.ContinuousField == name) document.EndContinuous(false);
        }
        string label = Caption(name) + "##" + id;
        if (value.ValueKind == JsonValueKind.Null && field.Kind is not (AssetFieldKind.String or AssetFieldKind.Reference))
        {
            ui.Text(name + "  ·  空");
            return;
        }
        switch (field.Kind)
        {
            case AssetFieldKind.Reference:
                ImGuiEditorShell.References.Draw(ui, id, name, field.ReferenceType, value, Set);
                break;
            case AssetFieldKind.Boolean:
                bool before = value.GetBoolean();
                if (ui.Checkbox(label, before) != before) Scalar(before ? "false" : "true");
                break;
            case AssetFieldKind.String:
                if (ui.InputTextOnEnter(label, value.GetString() ?? ""))
                    Scalar("\"" + JsonEncodedText.Encode(ui.AcceptedText()) + "\"");
                break;
            case AssetFieldKind.Enum:
                var current = field.Choices.FirstOrDefault(c => c.Number == value.GetRawText());
                fields.Choice(ui, id, name, current?.Name ?? value.GetRawText(),
                    field.Choices.Select(c => c.Name).ToArray(), option =>
                        Scalar(field.Choices.First(c => c.Name == option).Number));
                break;
            case AssetFieldKind.Int32:
            case AssetFieldKind.Single:
                bool integer = field.Kind == AssetFieldKind.Int32;
                if (field.Minimum is double min && field.Maximum is double max)
                {
                    if (integer)
                    {
                        int n = value.GetInt32();
                        int result = ui.SliderInt(label, n, (int)min, (int)max);
                        Adjust(n != result ? result.ToString(CultureInfo.InvariantCulture) : null);
                    }
                    else
                    {
                        float n = value.GetSingle();
                        float result = ui.SliderFloat(label, n, (float)min, (float)max);
                        Adjust(n != result ? Format(result) : null);
                    }
                }
                fields.Number(ui, id, name, value, integer, input =>
                {
                    if (field.Minimum is double lo && field.Maximum is double hi)
                    {
                        double n = integer ? (double)input.GetInt32() : input.GetSingle();
                        if (n < lo || n > hi) throw new FormatException($"范围 {lo:G6} 到 {hi:G6}");
                    }
                    Set(input);
                });
                break;
            case AssetFieldKind.Vector2:
            case AssetFieldKind.Vector3:
            case AssetFieldKind.Vector4:
            case AssetFieldKind.Color3:
            case AssetFieldKind.Color4:
                int count = value.GetArrayLength();
                bool color = field.Kind is AssetFieldKind.Color3 or AssetFieldKind.Color4;
                if (color)
                {
                    var initial = new ColorValue { r = value[0].GetSingle(), g = value[1].GetSingle(),
                        b = value[2].GetSingle(), a = count == 4 ? value[3].GetSingle() : 1 };
                    var next = ui.ColorEdit(label, initial, count == 4);
                    Adjust(next.r != initial.r || next.g != initial.g || next.b != initial.b || next.a != initial.a
                        ? "[" + string.Join(",", new[] { next.r, next.g, next.b, next.a }.Take(count).Select(Format)) + "]" : null);
                }
                for (int axis = 0; axis < count; ++axis)
                    fields.Number(ui, id + ":" + axis, name + "." + (color ? "RGBA" : "XYZW")[axis], value[axis], false,
                        n => Scalar("[" + string.Join(",", value.EnumerateArray().Select((v,i) =>
                            (axis == i ? n : v).GetRawText())) + "]"));
                break;
            case AssetFieldKind.Object: break;
            case AssetFieldKind.Collection: ui.Text(name + "  ·  " + value.GetArrayLength() + " 项（只读）"); break;
            default: ui.Text(name + "  " + value); break;
        }
    }

    private static string Format(float f) => f.ToString("R", CultureInfo.InvariantCulture);
}
