using System;
using System.Collections.Generic;
using System.Numerics;

namespace Scripting.Managed.Input
{
    /// <summary>Zero-allocation O(1) handle for an action inside a specific InputActionSnapshot revision.</summary>
    public readonly record struct InputActionId(int Index)
    {
        public static readonly InputActionId Invalid = new(-1);
        public bool IsValid => Index >= 0;
    }

    /// <summary>Aggregated per-frame state of a single declarative input action.</summary>
    public readonly record struct InputActionState(ButtonState Button, float Axis1D, Vector2 Axis2D)
    {
        public bool Active =>
            Button.Held || Button.Pressed || MathF.Abs(Axis1D) > 1e-4f || Axis2D.LengthSquared() > 1e-8f;
    }

    /// <summary>
    /// Immutable per-frame action input snapshot published via GameUpdateContext.Actions.
    /// Retaining an older snapshot across frames or on worker threads is race-free and never touches native windows.
    /// </summary>
    public sealed class InputActionSnapshot
    {
        private static readonly IReadOnlyDictionary<string, int> EmptyIndex =
            new Dictionary<string, int>(0, StringComparer.OrdinalIgnoreCase);

        public static readonly InputActionSnapshot Empty =
            new(0, 0, Array.Empty<InputActionState>(), EmptyIndex);

        private readonly InputActionState[] states;
        private readonly IReadOnlyDictionary<string, int> nameToIndex;

        public ulong Update { get; }
        public int Revision { get; }
        public int Count => states.Length;

        internal InputActionSnapshot(
            ulong update,
            int revision,
            InputActionState[] states,
            IReadOnlyDictionary<string, int> nameToIndex)
        {
            Update = update;
            Revision = revision;
            this.states = states ?? Array.Empty<InputActionState>();
            this.nameToIndex = nameToIndex ?? EmptyIndex;
        }

        public bool TryGetId(string actionName, out InputActionId id)
        {
            if (!string.IsNullOrEmpty(actionName) && nameToIndex.TryGetValue(actionName, out int index))
            {
                id = new InputActionId(index);
                return true;
            }
            id = InputActionId.Invalid;
            return false;
        }

        public InputActionState Get(InputActionId id)
        {
            int idx = id.Index;
            return (uint)idx < (uint)states.Length ? states[idx] : default;
        }

        public InputActionState Get(string actionName)
        {
            if (!string.IsNullOrEmpty(actionName) && nameToIndex.TryGetValue(actionName, out int idx) &&
                (uint)idx < (uint)states.Length)
            {
                return states[idx];
            }
            return default;
        }

        public ButtonState GetButton(string actionName) => Get(actionName).Button;
        public float GetAxis1D(string actionName) => Get(actionName).Axis1D;
        public Vector2 GetAxis2D(string actionName) => Get(actionName).Axis2D;
    }
}
