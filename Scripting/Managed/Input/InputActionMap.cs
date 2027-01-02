using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Scripting.Managed.Input
{
    public enum InputActionKind
    {
        Button = 0,
        Axis1D = 1,
        Axis2D = 2,
    }

    public enum InputBindingKind
    {
        Digital = 0,
        Composite1D = 1,
        Composite2D = 2,
        AnalogAxis = 3,
    }

    /// <summary>Value-comparable declarative binding entry inside an InputActionDefinition.</summary>
    public sealed record InputBinding
    {
        public InputBindingKind Kind { get; init; }
        public InputControl Control { get; init; } = new(InputDeviceKind.Keyboard, -1);
        public InputModifiers Modifiers { get; init; } = InputModifiers.None;
        public InputControl Negative { get; init; } = new(InputDeviceKind.Keyboard, -1);
        public InputControl Positive { get; init; } = new(InputDeviceKind.Keyboard, -1);
        public InputControl Up { get; init; } = new(InputDeviceKind.Keyboard, -1);
        public InputControl Down { get; init; } = new(InputDeviceKind.Keyboard, -1);
        public InputControl Left { get; init; } = new(InputDeviceKind.Keyboard, -1);
        public InputControl Right { get; init; } = new(InputDeviceKind.Keyboard, -1);
        public float Deadzone { get; init; } = 0.15f;

        public static InputBinding Key(int keyCode, InputModifiers modifiers = InputModifiers.None) =>
            Digital(InputControl.Key(keyCode), modifiers);

        public static InputBinding Mouse(int mouseButton, InputModifiers modifiers = InputModifiers.None) =>
            Digital(InputControl.MouseButton(mouseButton), modifiers);

        public static InputBinding Digital(InputControl control, InputModifiers modifiers = InputModifiers.None) =>
            new()
            {
                Kind = InputBindingKind.Digital,
                Control = control,
                Modifiers = modifiers,
            };

        public static InputBinding Composite1D(InputControl negative, InputControl positive) =>
            new()
            {
                Kind = InputBindingKind.Composite1D,
                Negative = negative,
                Positive = positive,
            };

        public static InputBinding Composite2D(InputControl up, InputControl down, InputControl left, InputControl right) =>
            new()
            {
                Kind = InputBindingKind.Composite2D,
                Up = up,
                Down = down,
                Left = left,
                Right = right,
            };

        public static InputBinding AnalogAxis(InputControl control, float deadzone = 0.15f) =>
            new()
            {
                Kind = InputBindingKind.AnalogAxis,
                Control = control,
                Deadzone = deadzone,
            };

        public bool ValidateFor(InputActionKind actionKind, out string error)
        {
            switch (Kind)
            {
                case InputBindingKind.Digital:
                    if (actionKind != InputActionKind.Button)
                    {
                        error = $"Digital binding is only valid on Button actions (got {actionKind}).";
                        return false;
                    }
                    if (!Control.IsValid)
                    {
                        error = $"Digital binding has invalid control ({Control.Device}, {Control.Code}).";
                        return false;
                    }
                    break;

                case InputBindingKind.Composite1D:
                    if (actionKind != InputActionKind.Axis1D)
                    {
                        error = $"Composite1D binding is only valid on Axis1D actions (got {actionKind}).";
                        return false;
                    }
                    if (!Negative.IsValid || !Positive.IsValid)
                    {
                        error = "Composite1D binding requires valid Negative and Positive controls.";
                        return false;
                    }
                    break;

                case InputBindingKind.Composite2D:
                    if (actionKind != InputActionKind.Axis2D)
                    {
                        error = $"Composite2D binding is only valid on Axis2D actions (got {actionKind}).";
                        return false;
                    }
                    if (!Up.IsValid || !Down.IsValid || !Left.IsValid || !Right.IsValid)
                    {
                        error = "Composite2D binding requires valid Up, Down, Left, and Right controls.";
                        return false;
                    }
                    break;

                case InputBindingKind.AnalogAxis:
                    if (actionKind != InputActionKind.Axis1D)
                    {
                        error = $"AnalogAxis binding is only valid on Axis1D actions (got {actionKind}).";
                        return false;
                    }
                    if (!Control.IsValid)
                    {
                        error = $"AnalogAxis binding has invalid control ({Control.Device}, {Control.Code}).";
                        return false;
                    }
                    if (!float.IsFinite(Deadzone) || Deadzone < 0f || Deadzone >= 1f)
                    {
                        error = $"AnalogAxis Deadzone must be finite in [0, 1), got {Deadzone}.";
                        return false;
                    }
                    break;

                default:
                    error = $"Unsupported binding kind '{Kind}'.";
                    return false;
            }

            error = null;
            return true;
        }
    }

    public sealed class InputActionDefinition
    {
        public string Name { get; set; }
        public InputActionKind Kind { get; set; }
        public List<InputBinding> Bindings { get; } = new();

        public InputActionDefinition(string name, InputActionKind kind, IEnumerable<InputBinding> bindings = null)
        {
            Name = name;
            Kind = kind;
            if (bindings != null)
                Bindings.AddRange(bindings);
        }

        public InputActionDefinition Clone()
        {
            var copy = new InputActionDefinition(Name, Kind);
            for (int i = 0; i < Bindings.Count; ++i)
                copy.Bindings.Add(Bindings[i] != null ? Bindings[i] with { } : null);
            return copy;
        }
    }

    /// <summary>
    /// Declarative input action map supporting Button, Axis1D, and Axis2D actions, runtime rebinding,
    /// schema v1 JSON serialization, atomic file save, and corrupt-safe default fallback loading.
    /// </summary>
    public sealed class InputActionMap
    {
        public const int CurrentSchemaVersion = 1;

        private readonly List<InputActionDefinition> actions = new();

        public string Name { get; set; }
        public IReadOnlyList<InputActionDefinition> Actions => actions;

        public InputActionMap(string name = "Default")
        {
            Name = string.IsNullOrWhiteSpace(name) ? "Default" : name.Trim();
        }

        public InputActionMap AddButton(string name, params InputBinding[] bindings) =>
            AddAction(name, InputActionKind.Button, bindings);

        public InputActionMap AddAxis1D(string name, params InputBinding[] bindings) =>
            AddAction(name, InputActionKind.Axis1D, bindings);

        public InputActionMap AddAxis2D(string name, params InputBinding[] bindings) =>
            AddAction(name, InputActionKind.Axis2D, bindings);

        public InputActionMap AddAction(string name, InputActionKind kind, IEnumerable<InputBinding> bindings)
        {
            if (string.IsNullOrWhiteSpace(name))
                throw new ArgumentException("Action name must not be empty.", nameof(name));
            string trimmed = name.Trim();
            if (Find(trimmed) != null)
                throw new ArgumentException($"Duplicate action name '{trimmed}'.", nameof(name));
            var def = new InputActionDefinition(trimmed, kind, bindings);
            actions.Add(def);
            return this;
        }

        public InputActionDefinition Find(string actionName)
        {
            if (string.IsNullOrWhiteSpace(actionName)) return null;
            for (int i = 0; i < actions.Count; ++i)
            {
                if (string.Equals(actions[i].Name, actionName, StringComparison.OrdinalIgnoreCase))
                    return actions[i];
            }
            return null;
        }

        public bool TryRebind(string actionName, int bindingIndex, InputBinding newBinding, out string error)
        {
            var def = Find(actionName);
            if (def == null)
            {
                error = $"Unknown input action '{actionName}'.";
                return false;
            }
            if (bindingIndex < 0 || bindingIndex >= def.Bindings.Count)
            {
                error = $"Binding index {bindingIndex} out of range for action '{def.Name}' (count={def.Bindings.Count}).";
                return false;
            }
            if (newBinding == null)
            {
                error = "New binding must not be null.";
                return false;
            }
            if (!newBinding.ValidateFor(def.Kind, out error))
                return false;

            def.Bindings[bindingIndex] = newBinding with { };
            error = null;
            return true;
        }

        public bool TryReplaceBindings(string actionName, IReadOnlyList<InputBinding> bindings, out string error)
        {
            var def = Find(actionName);
            if (def == null)
            {
                error = $"Unknown input action '{actionName}'.";
                return false;
            }
            if (bindings == null)
            {
                error = "Bindings collection must not be null.";
                return false;
            }
            var validated = new List<InputBinding>(bindings.Count);
            for (int i = 0; i < bindings.Count; ++i)
            {
                var b = bindings[i];
                if (b == null)
                {
                    error = $"Binding {i} on action '{def.Name}' is null.";
                    return false;
                }
                if (!b.ValidateFor(def.Kind, out error))
                    return false;
                validated.Add(b with { });
            }
            def.Bindings.Clear();
            def.Bindings.AddRange(validated);
            error = null;
            return true;
        }

        public void ReplaceBindings(string actionName, IReadOnlyList<InputBinding> bindings)
        {
            if (!TryReplaceBindings(actionName, bindings, out string error))
                throw new ArgumentException(error, nameof(bindings));
        }

        public void ResetTo(InputActionMap defaults)
        {
            if (defaults == null) throw new ArgumentNullException(nameof(defaults));
            if (!defaults.Validate(out string error))
                throw new ArgumentException(error, nameof(defaults));
            Name = defaults.Name;
            actions.Clear();
            for (int i = 0; i < defaults.actions.Count; ++i)
                actions.Add(defaults.actions[i].Clone());
        }

        public InputActionMap Clone()
        {
            var copy = new InputActionMap(Name);
            for (int i = 0; i < actions.Count; ++i)
                copy.actions.Add(actions[i].Clone());
            return copy;
        }

        public bool Validate(out string error)
        {
            if (string.IsNullOrWhiteSpace(Name))
            {
                error = "Action map name must not be empty.";
                return false;
            }
            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            for (int i = 0; i < actions.Count; ++i)
            {
                var def = actions[i];
                if (def == null || string.IsNullOrWhiteSpace(def.Name))
                {
                    error = $"Action at index {i} has an empty name.";
                    return false;
                }
                if (!seen.Add(def.Name.Trim()))
                {
                    error = $"Duplicate action name '{def.Name}'.";
                    return false;
                }
                if (!Enum.IsDefined(typeof(InputActionKind), def.Kind))
                {
                    error = $"Action '{def.Name}' has invalid kind '{def.Kind}'.";
                    return false;
                }
                for (int j = 0; j < def.Bindings.Count; ++j)
                {
                    var b = def.Bindings[j];
                    if (b == null)
                    {
                        error = $"Action '{def.Name}' binding {j} is null.";
                        return false;
                    }
                    if (!b.ValidateFor(def.Kind, out string bErr))
                    {
                        error = $"Action '{def.Name}' binding {j}: {bErr}";
                        return false;
                    }
                }
            }
            error = null;
            return true;
        }

        // ---- Schema v1 JSON serialization & atomic persistence ----

        private sealed class MapDto
        {
            [JsonPropertyName("schemaVersion")] public int SchemaVersion { get; set; }
            [JsonPropertyName("name")] public string Name { get; set; }
            [JsonPropertyName("actions")] public List<ActionDto> Actions { get; set; }
        }

        private sealed class ActionDto
        {
            [JsonPropertyName("name")] public string Name { get; set; }
            [JsonPropertyName("kind")] public string Kind { get; set; }
            [JsonPropertyName("bindings")] public List<BindingDto> Bindings { get; set; }
        }

        private sealed class ControlDto
        {
            [JsonPropertyName("device")] public string Device { get; set; }
            [JsonPropertyName("code")] public int? Code { get; set; }
        }

        private sealed class BindingDto
        {
            [JsonPropertyName("kind")] public string Kind { get; set; }
            [JsonPropertyName("control")] public ControlDto Control { get; set; }
            [JsonPropertyName("modifiers")] public List<string> Modifiers { get; set; }
            [JsonPropertyName("negative")] public ControlDto Negative { get; set; }
            [JsonPropertyName("positive")] public ControlDto Positive { get; set; }
            [JsonPropertyName("up")] public ControlDto Up { get; set; }
            [JsonPropertyName("down")] public ControlDto Down { get; set; }
            [JsonPropertyName("left")] public ControlDto Left { get; set; }
            [JsonPropertyName("right")] public ControlDto Right { get; set; }
            [JsonPropertyName("deadzone")] public float? Deadzone { get; set; }
        }

        private static readonly JsonSerializerOptions JsonOptions = new()
        {
            WriteIndented = true,
            DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
            ReadCommentHandling = JsonCommentHandling.Skip,
            AllowTrailingCommas = true,
        };

        private static ControlDto ToDto(InputControl c) => new() { Device = c.Device.ToString(), Code = c.Code };

        private static bool TryParseControl(ControlDto dto, out InputControl control, out string error)
        {
            control = default;
            if (dto == null || string.IsNullOrWhiteSpace(dto.Device) || !dto.Code.HasValue)
            {
                error = "Missing control object, device, or code.";
                return false;
            }
            if (!Enum.TryParse<InputDeviceKind>(dto.Device, ignoreCase: true, out var dev) ||
                !Enum.IsDefined(typeof(InputDeviceKind), dev))
            {
                error = $"Unknown input device '{dto.Device}'.";
                return false;
            }
            control = new InputControl(dev, dto.Code.Value);
            if (!control.IsValid)
            {
                error = $"Invalid control code {dto.Code} for device '{dev}'.";
                return false;
            }
            error = null;
            return true;
        }

        private static List<string> ToModifierList(InputModifiers mods)
        {
            if (mods == InputModifiers.None) return null;
            var list = new List<string>(3);
            if ((mods & InputModifiers.Shift) != 0) list.Add("Shift");
            if ((mods & InputModifiers.Ctrl) != 0) list.Add("Ctrl");
            if ((mods & InputModifiers.Alt) != 0) list.Add("Alt");
            return list;
        }

        private static bool TryParseModifiers(List<string> list, out InputModifiers mods, out string error)
        {
            mods = InputModifiers.None;
            if (list == null)
            {
                error = null;
                return true;
            }
            for (int i = 0; i < list.Count; ++i)
            {
                string token = list[i];
                if (string.Equals(token, "Shift", StringComparison.OrdinalIgnoreCase)) mods |= InputModifiers.Shift;
                else if (string.Equals(token, "Ctrl", StringComparison.OrdinalIgnoreCase)) mods |= InputModifiers.Ctrl;
                else if (string.Equals(token, "Alt", StringComparison.OrdinalIgnoreCase)) mods |= InputModifiers.Alt;
                else
                {
                    error = $"Unknown modifier '{token}'.";
                    return false;
                }
            }
            error = null;
            return true;
        }

        public string ToJson()
        {
            if (!Validate(out string error))
                throw new InvalidOperationException("Cannot serialize invalid InputActionMap: " + error);

            var dto = new MapDto
            {
                SchemaVersion = CurrentSchemaVersion,
                Name = Name,
                Actions = new List<ActionDto>(actions.Count),
            };
            for (int i = 0; i < actions.Count; ++i)
            {
                var def = actions[i];
                var aDto = new ActionDto
                {
                    Name = def.Name,
                    Kind = def.Kind.ToString(),
                    Bindings = new List<BindingDto>(def.Bindings.Count),
                };
                for (int j = 0; j < def.Bindings.Count; ++j)
                {
                    var b = def.Bindings[j];
                    var bDto = new BindingDto { Kind = b.Kind.ToString() };
                    switch (b.Kind)
                    {
                        case InputBindingKind.Digital:
                            bDto.Control = ToDto(b.Control);
                            bDto.Modifiers = ToModifierList(b.Modifiers);
                            break;
                        case InputBindingKind.Composite1D:
                            bDto.Negative = ToDto(b.Negative);
                            bDto.Positive = ToDto(b.Positive);
                            break;
                        case InputBindingKind.Composite2D:
                            bDto.Up = ToDto(b.Up);
                            bDto.Down = ToDto(b.Down);
                            bDto.Left = ToDto(b.Left);
                            bDto.Right = ToDto(b.Right);
                            break;
                        case InputBindingKind.AnalogAxis:
                            bDto.Control = ToDto(b.Control);
                            bDto.Deadzone = b.Deadzone;
                            break;
                    }
                    aDto.Bindings.Add(bDto);
                }
                dto.Actions.Add(aDto);
            }
            return JsonSerializer.Serialize(dto, JsonOptions);
        }

        public static bool TryFromJson(string json, out InputActionMap map, out string error)
        {
            map = null;
            if (string.IsNullOrWhiteSpace(json))
            {
                error = "InputActionMap JSON is empty.";
                return false;
            }
            MapDto dto;
            try
            {
                dto = JsonSerializer.Deserialize<MapDto>(json, JsonOptions);
            }
            catch (Exception ex)
            {
                error = "Malformed InputActionMap JSON: " + ex.Message;
                return false;
            }
            if (dto == null)
            {
                error = "InputActionMap JSON deserialized to null.";
                return false;
            }
            if (dto.SchemaVersion != CurrentSchemaVersion)
            {
                error = $"Unsupported InputActionMap schemaVersion {dto.SchemaVersion} (expected {CurrentSchemaVersion}).";
                return false;
            }
            if (string.IsNullOrWhiteSpace(dto.Name) || dto.Actions == null)
            {
                error = "InputActionMap JSON missing name or actions array.";
                return false;
            }

            var parsed = new InputActionMap(dto.Name);
            for (int i = 0; i < dto.Actions.Count; ++i)
            {
                var aDto = dto.Actions[i];
                if (aDto == null || string.IsNullOrWhiteSpace(aDto.Name))
                {
                    error = $"Action {i} missing name.";
                    return false;
                }
                if (!Enum.TryParse<InputActionKind>(aDto.Kind ?? string.Empty, ignoreCase: true, out var kind) ||
                    !Enum.IsDefined(typeof(InputActionKind), kind))
                {
                    error = $"Action '{aDto.Name}' has invalid kind '{aDto.Kind}'.";
                    return false;
                }
                var bindings = new List<InputBinding>();
                if (aDto.Bindings != null)
                {
                    for (int j = 0; j < aDto.Bindings.Count; ++j)
                    {
                        var bDto = aDto.Bindings[j];
                        if (bDto == null || !Enum.TryParse<InputBindingKind>(bDto.Kind ?? string.Empty, ignoreCase: true, out var bKind) ||
                            !Enum.IsDefined(typeof(InputBindingKind), bKind))
                        {
                            error = $"Action '{aDto.Name}' binding {j} has invalid kind '{bDto?.Kind}'.";
                            return false;
                        }
                        InputBinding binding;
                        switch (bKind)
                        {
                            case InputBindingKind.Digital:
                                if (!TryParseControl(bDto.Control, out var dc, out error)) return false;
                                if (!TryParseModifiers(bDto.Modifiers, out var mods, out error)) return false;
                                binding = InputBinding.Digital(dc, mods);
                                break;
                            case InputBindingKind.Composite1D:
                                if (!TryParseControl(bDto.Negative, out var neg, out error)) return false;
                                if (!TryParseControl(bDto.Positive, out var pos, out error)) return false;
                                binding = InputBinding.Composite1D(neg, pos);
                                break;
                            case InputBindingKind.Composite2D:
                                if (!TryParseControl(bDto.Up, out var up, out error)) return false;
                                if (!TryParseControl(bDto.Down, out var down, out error)) return false;
                                if (!TryParseControl(bDto.Left, out var left, out error)) return false;
                                if (!TryParseControl(bDto.Right, out var right, out error)) return false;
                                binding = InputBinding.Composite2D(up, down, left, right);
                                break;
                            case InputBindingKind.AnalogAxis:
                                if (!TryParseControl(bDto.Control, out var ac, out error)) return false;
                                binding = InputBinding.AnalogAxis(ac, bDto.Deadzone ?? 0.15f);
                                break;
                            default:
                                error = $"Unsupported binding kind '{bKind}'.";
                                return false;
                        }
                        bindings.Add(binding);
                    }
                }
                if (parsed.Find(aDto.Name.Trim()) != null)
                {
                    error = $"Duplicate action name '{aDto.Name}'.";
                    return false;
                }
                parsed.AddAction(aDto.Name.Trim(), kind, bindings);
            }

            if (!parsed.Validate(out error))
                return false;

            map = parsed;
            error = null;
            return true;
        }

        /// <summary>Atomically writes schema v1 JSON to disk via temp file + File.Move(overwrite: true).</summary>
        public void Save(string path)
        {
            if (string.IsNullOrWhiteSpace(path))
                throw new ArgumentException("Save path must not be empty.", nameof(path));
            string json = ToJson();
            string fullPath = Path.GetFullPath(path);
            string dir = Path.GetDirectoryName(fullPath);
            if (!string.IsNullOrEmpty(dir))
                Directory.CreateDirectory(dir);
            string tmpPath = fullPath + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                File.WriteAllText(tmpPath, json, new UTF8Encoding(encoderShouldEmitUTF8Identifier: false));
                File.Move(tmpPath, fullPath, overwrite: true);
            }
            finally
            {
                if (File.Exists(tmpPath))
                {
                    try { File.Delete(tmpPath); } catch { /* best effort cleanup */ }
                }
            }
        }

        /// <summary>
        /// Loads an InputActionMap from disk; falls back safely to <paramref name="defaultFactory"/> without throwing
        /// when the path is empty/invalid, missing, unreadable, malformed, unsupported schemaVersion, or fails validation.
        /// </summary>
        public static InputActionMap LoadOrDefault(string path, Func<InputActionMap> defaultFactory, out bool usedFallback)
        {
            if (defaultFactory == null) throw new ArgumentNullException(nameof(defaultFactory));
            if (!string.IsNullOrWhiteSpace(path))
            {
                try
                {
                    if (File.Exists(path))
                    {
                        string text = File.ReadAllText(path, Encoding.UTF8);
                        if (TryFromJson(text, out var loaded, out _))
                        {
                            usedFallback = false;
                            return loaded;
                        }
                    }
                }
                catch
                {
                    // Fall back safely on any IO / invalid path / permission failure.
                }
            }
            usedFallback = true;
            return defaultFactory() ?? new InputActionMap();
        }
    }
}
