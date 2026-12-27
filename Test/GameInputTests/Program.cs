using System;
using Scripting.Managed;

internal sealed class RecordingScript : IGameScript, Scripting.Managed.Scene.IProjectSceneComponents
{
    public void RegisterSceneComponents(Scripting.Managed.Scene.SceneComponentRegistry registry) =>
        Cascaded.Generated.GameInputTests.SceneComponents.Register(registry);
    internal GameUpdateContext Last;
    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) => Last = update;
}

internal static class Program
{
    private static void Check(bool ok, string message)
    {
        if (!ok) throw new InvalidOperationException(message);
    }

    private static void Main(string[] args)
    {
        if (Array.IndexOf(args, "--script-compiler") >= 0) GameScriptCompilerTests.Run();
        AssetAuthoringTests.Run();
        ReferenceTests.Run();
        EditorPlayTests.Run();
        FixedStepTests.Run();
        ComponentPersistenceTests.Run();
        const int device = 17;
        const int button = 3;
        var input = new GameInput(device, forwardControl: button);
        uint count = 0;
        bool down = false;
        void SetButton(bool value)
        {
            if (down == value) return;
            down = value;
            count++;
        }
        uint Read(int source, int control)
        {
            Check(source == device && control == button, "source assignment or binding changed");
            return count;
        }

        input.RouteTo(Read);
        SetButton(true);
        SetButton(true);
        SetButton(false);
        var first = new RecordingScript();
        var second = new RecordingScript();
        var scripts = new[] { first, second };
        GameAssembly.DispatchUpdate(scripts, input.BeginUpdate(.025));
        var retained = first.Last.Input;
        Check(ReferenceEquals(retained, second.Last.Input) && first.Last.DeltaSeconds == .025 &&
              retained.MoveForward == new ButtonState(true, false, true), "shared short press");

        GameAssembly.DispatchUpdate(scripts, input.BeginUpdate(.016));
        Check(second.Last.Input.Update == retained.Update + 1 && second.Last.Input.MoveForward == default &&
              retained.MoveForward.Released, "edges replayed or older snapshot changed");

        SetButton(true);
        Check(input.BeginUpdate(.016).Input.MoveForward.Held, "held");
        input.RouteTo(null);
        Check(input.BeginUpdate(.016).Input.MoveForward == new ButtonState(false, false, true), "target revoked");
        input.RouteTo(Read);
        Check(input.BeginUpdate(.016).Input.MoveForward == default, "held key reactivated on target change");
        SetButton(false);
        SetButton(true);
        Check(input.BeginUpdate(.016).Input.MoveForward == new ButtonState(true, true, false), "fresh press");
        Console.WriteLine("PASS: windowless source, two scripts, short press, snapshot retention and target switch");
    }
}
