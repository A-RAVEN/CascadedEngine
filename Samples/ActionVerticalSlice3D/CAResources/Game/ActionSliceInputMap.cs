using System;
using Scripting.Managed.Input;

namespace Cascaded.Samples.ActionVerticalSlice3D;

/// <summary>
/// Declarative keyboard + mouse InputActionMap contract for ActionVerticalSlice3D (INPUT-01a).
/// Pure CPU / zero native dependency so it can be shared directly with unit tests.
/// </summary>
public static class ActionSliceInputMap
{
    public const string ConfigEnvVar = "CASCADED_ACTION_SLICE_INPUT_CONFIG";

    public const string Move = "Move";
    public const string Jump = "Jump";
    public const string Sprint = "Sprint";
    public const string Attack = "Attack";
    public const string Dodge = "Dodge";
    public const string Pause = "Pause";

    public static InputActionMap CreateDefault() =>
        new InputActionMap("ActionVerticalSlice3D")
            .AddAxis2D(
                Move,
                InputBinding.Composite2D(
                    up: InputControl.Key(InputKeys.W),
                    down: InputControl.Key(InputKeys.S),
                    left: InputControl.Key(InputKeys.A),
                    right: InputControl.Key(InputKeys.D)))
            .AddButton(Jump, InputBinding.Key(InputKeys.Space))
            .AddButton(Sprint, InputBinding.Key(InputKeys.LeftShift), InputBinding.Key(InputKeys.RightShift))
            .AddButton(Attack, InputBinding.Key(InputKeys.J), InputBinding.Mouse(InputMouseButtons.Left))
            .AddButton(Dodge, InputBinding.Key(InputKeys.K), InputBinding.Mouse(InputMouseButtons.Right))
            .AddButton(Pause, InputBinding.Key(InputKeys.Escape));

    public static InputActionMap LoadConfigured(out bool usedFallback)
    {
        string overridePath = Environment.GetEnvironmentVariable(ConfigEnvVar);
        return InputActionMap.LoadOrDefault(overridePath, CreateDefault, out usedFallback);
    }
}
