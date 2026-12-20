using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;
using System.Text.Json;
using Scripting.Generated.Bindings.ImguiDisplay;

namespace Scripting.Managed.Editor;

// Per-inspector UI state contains no references to game assemblies or field accessors.
internal sealed class InspectorFields
{
    private string choices, failed, error;
    private long epoch;
    internal void Reset()
    {
        choices = failed = error = null;
        ++epoch;
    }

    internal static string Key(string id) => Convert.ToHexString(Encoding.UTF8.GetBytes(id));
    internal static string Caption(string id) => id.Replace('#', '＃');

    internal void Number(IImGui ui, string id, string label, JsonElement value, bool integer, Action<JsonElement> write)
    {
        string text = integer ? value.GetInt32().ToString(CultureInfo.InvariantCulture) :
            value.GetSingle().ToString("R", CultureInfo.InvariantCulture);
        if (ui.InputTextOnEnter(label + "##" + epoch + ":" + id, text))
        {
            try
            {
                write(ParseNumber(ui.AcceptedText(), integer));
                failed = error = null;
            }
            catch (Exception ex)
            {
                failed = id;
                error = ex.Message;
            }
        }
        if (failed == id) ui.TextWrapped(error);
    }

    internal static JsonElement ParseNumber(string input, bool integer)
    {
        if (integer)
        {
            if (!int.TryParse(input, NumberStyles.Integer, CultureInfo.InvariantCulture, out int n))
                throw new FormatException("请输入 32 位整数");
            return JsonDocumentValue(n.ToString(CultureInfo.InvariantCulture));
        }
        if (!float.TryParse(input, NumberStyles.Float, CultureInfo.InvariantCulture, out float f) || !float.IsFinite(f))
            throw new FormatException("请输入有限数值");
        return JsonDocumentValue(f.ToString("R", CultureInfo.InvariantCulture));
    }

    internal static JsonElement JsonDocumentValue(string json)
    {
        using var document = JsonDocument.Parse(json);
        return document.RootElement.Clone();
    }

    internal void Choice(IImGui ui, string id, string label, string value, IReadOnlyList<string> options, Action<string> write)
    {
        if (ui.Button(Caption(label + "  ·  " + value) + "##enum" + epoch + ":" + id))
            choices = choices == id ? null : id;
        if (choices != id) return;
        foreach (string option in options)
            if (ui.Selectable(Caption(option) + "##option" + epoch + ":" + id + ":" + Key(option), option == value))
            {
                choices = null;
                write(option);
                return;
            }
    }
}
