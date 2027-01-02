using System;

namespace Scripting.Managed.Input
{
    /// <summary>Physical input device family. Keyboard(1) and Mouse(2) match native cawindow::InputSource values.</summary>
    public enum InputDeviceKind
    {
        Keyboard = 1,
        Mouse = 2,
        Gamepad = 3,
    }

    /// <summary>Identifies a single physical control (key, mouse button, or reserved gamepad button/axis).</summary>
    public readonly record struct InputControl(InputDeviceKind Device, int Code)
    {
        public bool IsValid =>
            Code >= 0 &&
            (Device == InputDeviceKind.Keyboard || Device == InputDeviceKind.Mouse || Device == InputDeviceKind.Gamepad);

        public static InputControl Key(int keyCode) => new(InputDeviceKind.Keyboard, keyCode);
        public static InputControl MouseButton(int button) => new(InputDeviceKind.Mouse, button);
        public static InputControl GamepadButton(int button) => new(InputDeviceKind.Gamepad, button);
        public static InputControl GamepadAxis(int axis) => new(InputDeviceKind.Gamepad, axis);
    }

    /// <summary>Modifier key requirements evaluated on keyboard/mouse digital bindings (left or right key satisfies each flag).</summary>
    [Flags]
    public enum InputModifiers
    {
        None = 0,
        Shift = 1,
        Ctrl = 2,
        Alt = 4,
    }

    /// <summary>GLFW-aligned keyboard key codes matching native WindowInput.h.</summary>
    public static class InputKeys
    {
        public const int Space = 32;

        public const int D0 = 48;
        public const int D1 = 49;
        public const int D2 = 50;
        public const int D3 = 51;
        public const int D4 = 52;
        public const int D5 = 53;
        public const int D6 = 54;
        public const int D7 = 55;
        public const int D8 = 56;
        public const int D9 = 57;

        public const int A = 65;
        public const int B = 66;
        public const int C = 67;
        public const int D = 68;
        public const int E = 69;
        public const int F = 70;
        public const int G = 71;
        public const int H = 72;
        public const int I = 73;
        public const int J = 74;
        public const int K = 75;
        public const int L = 76;
        public const int M = 77;
        public const int N = 78;
        public const int O = 79;
        public const int P = 80;
        public const int Q = 81;
        public const int R = 82;
        public const int S = 83;
        public const int T = 84;
        public const int U = 85;
        public const int V = 86;
        public const int W = 87;
        public const int X = 88;
        public const int Y = 89;
        public const int Z = 90;

        public const int Escape = 256;
        public const int Enter = 257;
        public const int Tab = 258;
        public const int Backspace = 259;

        public const int Right = 262;
        public const int Left = 263;
        public const int Down = 264;
        public const int Up = 265;

        public const int F1 = 290;
        public const int F2 = 291;
        public const int F3 = 292;
        public const int F4 = 293;
        public const int F5 = 294;
        public const int F6 = 295;
        public const int F7 = 296;
        public const int F8 = 297;
        public const int F9 = 298;
        public const int F10 = 299;
        public const int F11 = 300;
        public const int F12 = 301;

        public const int LeftShift = 340;
        public const int LeftControl = 341;
        public const int LeftAlt = 342;
        public const int RightShift = 344;
        public const int RightControl = 345;
        public const int RightAlt = 346;
    }

    /// <summary>GLFW-aligned mouse button codes matching native WindowInput.h (source = 2).</summary>
    public static class InputMouseButtons
    {
        public const int Left = 0;
        public const int Right = 1;
        public const int Middle = 2;
        public const int Button4 = 3;
        public const int Button5 = 4;
    }
}
