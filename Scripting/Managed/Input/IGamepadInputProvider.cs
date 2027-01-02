namespace Scripting.Managed.Input
{
    /// <summary>
    /// Reserved hardware gamepad input provider contract (INPUT-01a -> INPUT-01b).
    /// Allows injecting simulated or future native XInput/Gamepad backends without changing InputActionMap or gameplay scripts.
    /// </summary>
    public interface IGamepadInputProvider
    {
        bool Connected { get; }
        ButtonState SampleButton(int code);
        float SampleAxis(int axisCode);
    }
}
