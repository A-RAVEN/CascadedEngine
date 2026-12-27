using System;

namespace Scripting.Managed
{
    public readonly record struct ButtonState(bool Pressed, bool Held, bool Released);
    public sealed record PlayerInputSnapshot(ulong Update, ButtonState MoveForward);
    public readonly record struct GameUpdateContext(double DeltaSeconds, PlayerInputSnapshot Input)
    {
        public PlayLifetime Play { get; internal init; }
        /// <summary>当前游戏会话的模块。编辑器空闲帧没有会话实例。</summary>
        public IGameModules Modules { get; internal init; } = GameModuleInstances.Empty;
        /// <summary>当前游戏会话的固定步长模拟时钟；工程在 OnUpdate 中显式调用 Advance 决定更新顺序。</summary>
        public FixedStepClock Simulation { get; internal init; }
    }

    // A local player's assigned source is stable across changes of input target.
    // The desktop adapter reads counters filtered by that target's native route.
    internal sealed class GameInput
    {
        private readonly int source;
        private readonly int forwardControl;
        private Func<int, int, uint> readTransitions;
        private uint cursor;
        private ulong update;
        private bool held, pressed, released, waitForRelease;

        internal GameInput(int source, int forwardControl)
        {
            this.source = source;
            this.forwardControl = forwardControl;
        }

        internal void RouteTo(Func<int, int, uint> target, bool previousTargetAlive = true)
        {
            if (target == readTransitions) return;
            if (previousTargetAlive) ReadChanges();
            released |= held;
            held = false;
            readTransitions = target;
            cursor = target?.Invoke(source, forwardControl) ?? 0;
            // Activating a target while a key is down requires a fresh press.
            waitForRelease = (cursor & 1) != 0;
        }

        internal GameUpdateContext BeginUpdate(double deltaSeconds)
        {
            ReadChanges();
            var state = new ButtonState(pressed, held, released);
            pressed = released = false;
            return new GameUpdateContext(deltaSeconds, new PlayerInputSnapshot(++update, state));
        }

        private void ReadChanges()
        {
            if (readTransitions == null) return;
            uint current = readTransitions(source, forwardControl);
            uint changes = unchecked(current - cursor);
            cursor = current;
            if (changes == 0) return;
            if (waitForRelease)
            {
                waitForRelease = false;
                if (--changes == 0) return;
            }
            bool down = (current & 1) != 0;
            pressed |= changes >= 2 || down;
            released |= changes >= 2 || !down;
            held = down;
        }
    }
}
