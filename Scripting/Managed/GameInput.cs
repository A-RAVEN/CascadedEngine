using System;

namespace Scripting.Managed
{
    public readonly record struct ButtonState(bool Pressed, bool Held, bool Released);

    public sealed record PlayerInputSnapshot(
        ulong Update,
        ButtonState MoveForward,
        ButtonState MoveBackward,
        ButtonState MoveLeft,
        ButtonState MoveRight,
        ButtonState Jump)
    {
        public PlayerInputSnapshot(ulong update, ButtonState moveForward)
            : this(update, moveForward, default, default, default, default) { }
    }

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
        private struct ButtonChannel
        {
            public readonly int Control;
            private uint cursor;
            private bool held, pressed, released, waitForRelease;

            public ButtonChannel(int control) => Control = control;

            public void RouteTo(int source, Func<int, int, uint> previous, Func<int, int, uint> next, bool previousTargetAlive)
            {
                if (Control < 0) return;
                if (previousTargetAlive) ReadChanges(source, previous);
                released |= held;
                held = false;
                cursor = next?.Invoke(source, Control) ?? 0;
                // Activating a target while a key is down requires a fresh press.
                waitForRelease = (cursor & 1) != 0;
            }

            public ButtonState Consume(int source, Func<int, int, uint> reader)
            {
                if (Control < 0) return default;
                ReadChanges(source, reader);
                var state = new ButtonState(pressed, held, released);
                pressed = released = false;
                return state;
            }

            private void ReadChanges(int source, Func<int, int, uint> reader)
            {
                if (reader == null || Control < 0) return;
                uint current = reader(source, Control);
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

        private readonly int source;
        private ButtonChannel forward, backward, left, right, jump;
        private Func<int, int, uint> readTransitions;
        private ulong update;

        internal GameInput(int source, int forwardControl)
            : this(source, forwardControl, -1, -1, -1, -1) { }

        internal GameInput(int source, int forwardControl, int backwardControl, int leftControl, int rightControl, int jumpControl)
        {
            this.source = source;
            forward = new ButtonChannel(forwardControl);
            backward = new ButtonChannel(backwardControl);
            left = new ButtonChannel(leftControl);
            right = new ButtonChannel(rightControl);
            jump = new ButtonChannel(jumpControl);
        }

        internal void RouteTo(Func<int, int, uint> target, bool previousTargetAlive = true)
        {
            if (target == readTransitions) return;
            var previous = readTransitions;
            forward.RouteTo(source, previous, target, previousTargetAlive);
            backward.RouteTo(source, previous, target, previousTargetAlive);
            left.RouteTo(source, previous, target, previousTargetAlive);
            right.RouteTo(source, previous, target, previousTargetAlive);
            jump.RouteTo(source, previous, target, previousTargetAlive);
            readTransitions = target;
        }

        internal GameUpdateContext BeginUpdate(double deltaSeconds)
        {
            var snapshot = new PlayerInputSnapshot(
                ++update,
                forward.Consume(source, readTransitions),
                backward.Consume(source, readTransitions),
                left.Consume(source, readTransitions),
                right.Consume(source, readTransitions),
                jump.Consume(source, readTransitions));
            return new GameUpdateContext(deltaSeconds, snapshot);
        }
    }
}
