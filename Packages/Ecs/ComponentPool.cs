using System;

namespace Cascaded.Ecs;

internal interface IComponentPool
{
    void RemoveIfPresent(int slot);
}

internal sealed class ComponentPool<T> : IComponentPool where T : unmanaged
{
    // Sparse entries encode the dense index plus one, leaving zero for absent components.
    private int[] _sparse = [];
    private int[] _slots = [];
    private T[] _values = [];

    public int Count { get; private set; }
    public int Capacity => _values.Length;
    public ReadOnlySpan<int> Slots => _slots.AsSpan(0, Count);

    public int FindIndex(int slot) => slot < _sparse.Length ? _sparse[slot] - 1 : -1;
    public int SlotAt(int index) => _slots[index];
    public ref T ValueAt(int index) => ref _values[index];

    public void Add(int slot, T value)
    {
        if (FindIndex(slot) >= 0)
            throw new InvalidOperationException("The entity already has this component.");

        if (slot >= _sparse.Length)
            Array.Resize(ref _sparse, StorageCapacity.Grow(_sparse.Length, slot + 1));

        int index = Count;
        if (index == _values.Length)
        {
            int capacity = StorageCapacity.Grow(_values.Length, index + 1);
            var slots = _slots;
            var values = _values;
            Array.Resize(ref slots, capacity);
            Array.Resize(ref values, capacity);
            _slots = slots;
            _values = values;
        }

        _slots[index] = slot;
        _values[index] = value;
        _sparse[slot] = index + 1;
        Count++;
    }

    public void RemoveAt(int slot, int index)
    {
        int last = --Count;
        if (index != last)
        {
            int movedSlot = _slots[last];
            _slots[index] = movedSlot;
            _values[index] = _values[last];
            _sparse[movedSlot] = index + 1;
        }

        _sparse[slot] = 0;
    }

    public void RemoveIfPresent(int slot)
    {
        int index = FindIndex(slot);
        if (index >= 0)
            RemoveAt(slot, index);
    }
}

internal static class StorageCapacity
{
    public static int Grow(int current, int minimum)
    {
        if (minimum > Array.MaxLength)
            throw new InvalidOperationException("The world has reached its storage limit.");

        int doubled = current <= Array.MaxLength / 2 ? current * 2 : Array.MaxLength;
        return Math.Max(Math.Max(4, minimum), doubled);
    }
}
