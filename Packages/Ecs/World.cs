using System;
using System.Collections.Generic;
using System.Threading;

namespace Cascaded.Ecs;

public delegate void WriteQuery<TWrite, TRead>(Entity entity, ref TWrite write, in TRead read)
    where TWrite : unmanaged
    where TRead : unmanaged;

public delegate void ReadQuery<TFirst, TSecond>(Entity entity, in TFirst first, in TSecond second)
    where TFirst : unmanaged
    where TSecond : unmanaged;

public delegate void ReadQuery<TFirst, TSecond, TThird>(
    Entity entity, in TFirst first, in TSecond second, in TThird third)
    where TFirst : unmanaged
    where TSecond : unmanaged
    where TThird : unmanaged;

public delegate void ReadQuery<TFirst, TSecond, TThird, TFourth>(
    Entity entity, in TFirst first, in TSecond second, in TThird third, in TFourth fourth)
    where TFirst : unmanaged
    where TSecond : unmanaged
    where TThird : unmanaged
    where TFourth : unmanaged;

/// <summary>One immutable input copied in Read order. The entity identifies the output destination.</summary>
public readonly record struct QueryRow<TFirst, TSecond>(Entity Entity, TFirst First, TSecond Second)
    where TFirst : unmanaged
    where TSecond : unmanaged;

/// <summary>Owns entities and component storage. Access a world from one caller at a time.</summary>
public sealed class World : IDisposable
{
    private const int NoFreeSlot = -1;
    private const int AliveSlot = -2;

    private static long s_lastWorldIdentity;
    private readonly long _identity = AllocateWorldIdentity();
    private Dictionary<Type, IComponentPool>? _pools = new();
    private EntitySlot[] _slots = [];
    private int _slotCount;
    private int _freeSlot = NoFreeSlot;
    private int _queryDepth;

    private struct EntitySlot
    {
        public uint Generation;
        public int NextFree;
    }

    public bool IsDisposed => _pools is null;

    /// <summary>Changes after each successful mutation and after a writable query exits.</summary>
    public ulong Revision { get; private set; }

    public Entity Create()
    {
        EnsureWritable();
        int slot = _freeSlot;
        if (slot == NoFreeSlot)
        {
            slot = _slotCount;
            if (slot == _slots.Length)
                Array.Resize(ref _slots, StorageCapacity.Grow(_slots.Length, slot + 1));

            _slots[slot].Generation = 1;
            _slotCount++;
        }
        else
        {
            _freeSlot = _slots[slot].NextFree;
        }

        _slots[slot].NextFree = AliveSlot;
        Revision++;
        return EntityAt(slot);
    }

    public void Destroy(Entity entity)
    {
        EnsureWritable();
        int slot = RequireAlive(entity);
        foreach (var pool in _pools!.Values)
            pool.RemoveIfPresent(slot);

        ref var entry = ref _slots[slot];
        if (entry.Generation == uint.MaxValue)
        {
            entry.NextFree = NoFreeSlot;
        }
        else
        {
            entry.Generation++;
            entry.NextFree = _freeSlot;
            _freeSlot = slot;
        }

        Revision++;
    }

    public bool IsAlive(Entity entity) =>
        !IsDisposed && entity.WorldIdentity == _identity && (uint)entity.Slot < (uint)_slotCount &&
        _slots[entity.Slot].NextFree == AliveSlot && _slots[entity.Slot].Generation == entity.Generation;

    public void Add<T>(Entity entity, T value) where T : unmanaged
    {
        EnsureWritable();
        int slot = RequireAlive(entity);
        var pool = FindPool<T>();
        if (pool is null)
        {
            pool = new ComponentPool<T>();
            pool.Add(slot, value);
            _pools!.Add(typeof(T), pool);
        }
        else
        {
            pool.Add(slot, value);
        }

        Revision++;
    }

    public void Set<T>(Entity entity, T value) where T : unmanaged
    {
        EnsureWritable();
        int slot = RequireAlive(entity);
        var pool = RequirePool<T>(slot, out int index);
        pool.ValueAt(index) = value;
        Revision++;
    }

    public T Get<T>(Entity entity) where T : unmanaged
    {
        int slot = RequireAlive(entity);
        var pool = RequirePool<T>(slot, out int index);
        return pool.ValueAt(index);
    }

    public bool TryGet<T>(Entity entity, out T value) where T : unmanaged
    {
        int slot = RequireAlive(entity);
        var pool = FindPool<T>();
        if (pool is not null)
        {
            int index = pool.FindIndex(slot);
            if (index >= 0)
            {
                value = pool.ValueAt(index);
                return true;
            }
        }

        value = default;
        return false;
    }

    public bool Has<T>(Entity entity) where T : unmanaged
    {
        int slot = RequireAlive(entity);
        return FindPool<T>()?.FindIndex(slot) >= 0;
    }

    public void Remove<T>(Entity entity) where T : unmanaged
    {
        EnsureWritable();
        int slot = RequireAlive(entity);
        var pool = RequirePool<T>(slot, out int index);
        pool.RemoveAt(slot, index);
        Revision++;
    }

    public int Count<T>() where T : unmanaged
    {
        ObjectDisposedException.ThrowIf(IsDisposed, this);
        return FindPool<T>()?.Count ?? 0;
    }

    /// <summary>Gets the number of rows allocated in the dense component pool.</summary>
    public int Capacity<T>() where T : unmanaged
    {
        ObjectDisposedException.ThrowIf(IsDisposed, this);
        return FindPool<T>()?.Capacity ?? 0;
    }

    /// <summary>Visits the intersection synchronously, with references valid for the callback.</summary>
    public void Query<TWrite, TRead>(WriteQuery<TWrite, TRead> callback)
        where TWrite : unmanaged
        where TRead : unmanaged
    {
        ArgumentNullException.ThrowIfNull(callback);
        EnsureWritable();
        if (typeof(TWrite) == typeof(TRead))
            throw new ArgumentException("A writable query requires two distinct component types.", nameof(callback));

        var write = FindPool<TWrite>();
        var read = FindPool<TRead>();
        _queryDepth++;
        try
        {
            if (write is null || read is null)
                return;

            if (write.Count <= read.Count)
            {
                for (int index = 0; index < write.Count; index++)
                {
                    int slot = write.SlotAt(index);
                    int match = read.FindIndex(slot);
                    if (match >= 0)
                        callback(EntityAt(slot), ref write.ValueAt(index), in read.ValueAt(match));
                }
            }
            else
            {
                for (int index = 0; index < read.Count; index++)
                {
                    int slot = read.SlotAt(index);
                    int match = write.FindIndex(slot);
                    if (match >= 0)
                        callback(EntityAt(slot), ref write.ValueAt(match), in read.ValueAt(index));
                }
            }
        }
        finally
        {
            _queryDepth--;
            Revision++;
        }
    }

    /// <summary>Visits the intersection synchronously with read-only component references.</summary>
    public void Read<TFirst, TSecond>(ReadQuery<TFirst, TSecond> callback)
        where TFirst : unmanaged
        where TSecond : unmanaged
    {
        ArgumentNullException.ThrowIfNull(callback);
        ObjectDisposedException.ThrowIf(IsDisposed, this);
        var first = FindPool<TFirst>();
        var second = FindPool<TSecond>();
        if (first is null || second is null)
            return;

        _queryDepth++;
        try
        {
            if (first.Count <= second.Count)
            {
                for (int index = 0; index < first.Count; index++)
                {
                    int slot = first.SlotAt(index);
                    int match = second.FindIndex(slot);
                    if (match >= 0)
                        callback(EntityAt(slot), in first.ValueAt(index), in second.ValueAt(match));
                }
            }
            else
            {
                for (int index = 0; index < second.Count; index++)
                {
                    int slot = second.SlotAt(index);
                    int match = first.FindIndex(slot);
                    if (match >= 0)
                        callback(EntityAt(slot), in first.ValueAt(match), in second.ValueAt(index));
                }
            }
        }
        finally
        {
            _queryDepth--;
        }
    }

    /// <summary>Visits the intersection synchronously. Row order is unspecified.</summary>
    public void Read<TFirst, TSecond, TThird>(ReadQuery<TFirst, TSecond, TThird> callback)
        where TFirst : unmanaged
        where TSecond : unmanaged
        where TThird : unmanaged
    {
        ArgumentNullException.ThrowIfNull(callback);
        ObjectDisposedException.ThrowIf(IsDisposed, this);
        var first = FindPool<TFirst>();
        var second = FindPool<TSecond>();
        var third = FindPool<TThird>();
        if (first is null || second is null || third is null)
            return;

        var slots = first.Slots;
        if (second.Count < slots.Length) slots = second.Slots;
        if (third.Count < slots.Length) slots = third.Slots;
        _queryDepth++;
        try
        {
            foreach (int slot in slots)
            {
                int a = first.FindIndex(slot);
                if (a < 0) continue;
                int b = second.FindIndex(slot);
                if (b < 0) continue;
                int c = third.FindIndex(slot);
                if (c < 0) continue;
                callback(EntityAt(slot), in first.ValueAt(a), in second.ValueAt(b), in third.ValueAt(c));
            }
        }
        finally
        {
            _queryDepth--;
        }
    }

    /// <summary>Visits the intersection synchronously. Row order is unspecified.</summary>
    public void Read<TFirst, TSecond, TThird, TFourth>(ReadQuery<TFirst, TSecond, TThird, TFourth> callback)
        where TFirst : unmanaged
        where TSecond : unmanaged
        where TThird : unmanaged
        where TFourth : unmanaged
    {
        ArgumentNullException.ThrowIfNull(callback);
        ObjectDisposedException.ThrowIf(IsDisposed, this);
        var first = FindPool<TFirst>();
        var second = FindPool<TSecond>();
        var third = FindPool<TThird>();
        var fourth = FindPool<TFourth>();
        if (first is null || second is null || third is null || fourth is null)
            return;

        var slots = first.Slots;
        if (second.Count < slots.Length) slots = second.Slots;
        if (third.Count < slots.Length) slots = third.Slots;
        if (fourth.Count < slots.Length) slots = fourth.Slots;
        _queryDepth++;
        try
        {
            foreach (int slot in slots)
            {
                int a = first.FindIndex(slot);
                if (a < 0) continue;
                int b = second.FindIndex(slot);
                if (b < 0) continue;
                int c = third.FindIndex(slot);
                if (c < 0) continue;
                int d = fourth.FindIndex(slot);
                if (d < 0) continue;
                callback(EntityAt(slot), in first.ValueAt(a), in second.ValueAt(b), in third.ValueAt(c), in fourth.ValueAt(d));
            }
        }
        finally
        {
            _queryDepth--;
        }
    }

    /// <summary>
    /// Apply one result per row of a complete Read query at the captured revision.
    /// Preserve Read order (including after swap removal) and keep both spans stable for the call.
    /// The world owner must serialize all access. Cancellation after admission finishes the batch.
    /// </summary>
    public bool TryApplyQueryResults<TWrite, TRead>(ulong revision, ReadOnlySpan<QueryRow<TWrite, TRead>> rows,
        ReadOnlySpan<TWrite> values, CancellationToken cancellationToken = default)
        where TWrite : unmanaged
        where TRead : unmanaged
    {
        EnsureOutsideQuery();
        if (typeof(TWrite) == typeof(TRead))
            throw new ArgumentException("A writable query requires two distinct component types.", nameof(rows));
        if (IsDisposed || Revision != revision || rows.Length != values.Length ||
            (ulong)rows.Length > ulong.MaxValue - revision || cancellationToken.IsCancellationRequested)
            return false;

        var write = FindPool<TWrite>();
        var read = FindPool<TRead>();
        if (write is null || read is null) return rows.IsEmpty;

        // Use exactly Read's traversal and tie break. Identity includes world and generation.
        // Matching the entire sequence rejects duplicate, omitted and reordered handles.
        bool first = write.Count <= read.Count;
        int count = Math.Min(write.Count, read.Count);
        int matched = 0;
        for (int i = 0; i < count; ++i)
        {
            int slot = first ? write.SlotAt(i) : read.SlotAt(i);
            if ((first ? read.FindIndex(slot) : write.FindIndex(slot)) < 0) continue;
            if (matched >= rows.Length || rows[matched].Entity != EntityAt(slot)) return false;
            ++matched;
        }

        if (matched != rows.Length || cancellationToken.IsCancellationRequested) return false;
        // No user callbacks, allocations or further cancellation checks after this point.
        for (int i = 0; i < rows.Length; ++i)
            write.ValueAt(write.FindIndex(rows[i].Entity.Slot)) = values[i];
        Revision += (ulong)matched;
        return true;
    }

    public void Dispose()
    {
        if (IsDisposed)
            return;

        EnsureOutsideQuery();
        _pools = null;
        _slots = [];
        if (Revision < ulong.MaxValue)
            Revision++;
    }

    private Entity EntityAt(int slot) => new(_identity, slot, _slots[slot].Generation);

    private int RequireAlive(Entity entity)
    {
        ObjectDisposedException.ThrowIf(IsDisposed, this);
        if (!IsAlive(entity))
            throw new InvalidOperationException("The entity is not alive in this world.");

        return entity.Slot;
    }

    private ComponentPool<T>? FindPool<T>() where T : unmanaged =>
        _pools!.TryGetValue(typeof(T), out var pool) ? (ComponentPool<T>)pool : null;

    private ComponentPool<T> RequirePool<T>(int slot, out int index) where T : unmanaged
    {
        var pool = FindPool<T>();
        if (pool is not null)
        {
            index = pool.FindIndex(slot);
            if (index >= 0)
                return pool;
        }

        throw new InvalidOperationException("The entity does not have this component.");
    }

    private void EnsureWritable()
    {
        ObjectDisposedException.ThrowIf(IsDisposed, this);
        EnsureOutsideQuery();
        if (Revision == ulong.MaxValue)
            throw new InvalidOperationException("The world has exhausted its revision numbers.");
    }

    private void EnsureOutsideQuery()
    {
        if (_queryDepth != 0)
            throw new InvalidOperationException("A world cannot be mutated during a query callback.");
    }

    private static long AllocateWorldIdentity()
    {
        long current;
        do
        {
            current = Volatile.Read(ref s_lastWorldIdentity);
            if (current == long.MaxValue)
                throw new InvalidOperationException("All world identities have been allocated.");
        }
        while (Interlocked.CompareExchange(ref s_lastWorldIdentity, current + 1, current) != current);

        return current + 1;
    }
}
