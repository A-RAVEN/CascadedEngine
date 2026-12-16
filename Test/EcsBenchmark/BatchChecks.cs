using System.Reflection;
using Cascaded.Ecs;
using EcsGame;
using Row = Cascaded.Ecs.QueryRow<EcsGame.Position, EcsGame.Velocity>;
using static EcsBenchmark.Acceptance;

namespace EcsBenchmark;

internal static class BatchChecks
{
    private enum Driver { WritePool, ReadPool, Tie }

    internal static void Run()
    {
        DenseRejections();
        foreach (var driver in Enum.GetValues<Driver>()) SwappedOrder(driver);
        OldGeneration();
        EmptyAndDisposed();
        RevisionLimit();
        QueryReentry();
        Console.WriteLine("PASS World batch writeback order, atomic rejection, revision limits and query guards");
    }

    private static void DenseRejections()
    {
        using var world = new World();
        using var foreign = new World();
        var writableOnly = Seed(world, 4);
        Seed(foreign, 4);
        Row[] rows = Capture(world);
        Position[] values = Results(rows);
        ulong revision = world.Revision;
        Check(rows.Length == 4 && revision == foreign.Revision, "The dense and foreign fixtures did not match.");
        try
        {
            world.TryApplyQueryResults<Position, Position>(revision, [], []);
            throw new InvalidOperationException("Writable and read-only pools must not alias.");
        }
        catch (ArgumentException) { }

        Reject("missing rows and values", world, revision, rows.AsSpan(0, 3), values.AsSpan(0, 3));
        Reject("missing result", world, revision, rows, values.AsSpan(0, 3));
        Reject("extra result", world, revision, rows, [.. values, values[0]]);
        Reject("extra row and result", world, revision, [.. rows, rows[0]], [.. values, values[0]]);
        Reject("repeated tail", world, revision, [.. rows.AsSpan(0, 3), rows[0]], values);
        Reject("exchanged tail rows", world, revision, [rows[0], rows[1], rows[3], rows[2]], values);

        Position unmatched = world.Get<Position>(writableOnly);
        var wrongTail = new Row(writableOnly, unmatched, default);
        Reject("tail lacking a read component", world, revision, [.. rows.AsSpan(0, 3), wrongTail], values);
        Check(world.Get<Position>(writableOnly) == unmatched, "The rejected tail changed an unmatched position.");

        Row[] otherRows = Capture(foreign);
        Check(rows[^1].Entity.Slot == otherRows[^1].Entity.Slot && rows[^1].Entity != otherRows[^1].Entity,
            "The cross-world fixture does not isolate world identity.");
        Reject("same-revision foreign tail", world, revision, [.. rows.AsSpan(0, 3), otherRows[^1]], values);
        Check(otherRows.SequenceEqual(Capture(foreign)) && foreign.Revision == revision, "A foreign row changed its source world.");

        using var canceled = new CancellationTokenSource();
        canceled.Cancel();
        Reject("already canceled", world, revision, rows, values, canceled.Token);

        world.Set(rows[^1].Entity, new Velocity(50, 60, 70));
        Reject("expired revision", world, revision, rows, values);
        Row[] current = Capture(world);
        Apply(world, current, Results(current));
        Check(world.Get<Position>(writableOnly) == unmatched, "A valid batch changed an unmatched position.");
    }

    private static void SwappedOrder(Driver driver)
    {
        using var world = new World();
        Entity[] entities = Enumerable.Range(0, 5).Select(i => AddMatch(world, i)).ToArray();
        Entity removed = entities[1];
        Position position = world.Get<Position>(removed);
        Velocity velocity = world.Get<Velocity>(removed);
        if (driver == Driver.ReadPool)
            world.Remove<Velocity>(removed);
        else
            world.Remove<Position>(removed);
        if (driver == Driver.Tie)
            world.Add(removed, position);

        int writeCount = world.Count<Position>(), readCount = world.Count<Velocity>();
        Check(driver switch
        {
            Driver.WritePool => writeCount < readCount,
            Driver.ReadPool => readCount < writeCount,
            _ => writeCount == readCount,
        }, $"The {driver} order fixture selected the wrong pool.");

        Row[] rows = Capture(world);
        int[] expected = driver == Driver.Tie ? [0, 4, 2, 3, 1] : [0, 4, 2, 3];
        Check(rows.Select(row => row.Entity.Slot).SequenceEqual(expected), $"Unexpected {driver} dense query order.");
        Row[] sorted = rows.OrderBy(row => row.Entity.Slot).ToArray();
        Reject($"slot order in {driver}", world, world.Revision, sorted, Results(sorted));
        Apply(world, rows, Results(rows));
        if (driver == Driver.ReadPool)
            Check(world.Get<Position>(removed) == position && !world.Has<Velocity>(removed), "The read-pool batch changed an unmatched entity.");
        else if (driver == Driver.WritePool)
            Check(world.Get<Velocity>(removed) == velocity && !world.Has<Position>(removed), "The write-pool batch changed an unmatched entity.");
    }

    private static void OldGeneration()
    {
        using var world = new World();
        Seed(world, 4);
        Row stale = Capture(world)[^1];
        world.Destroy(stale.Entity);
        Entity replacement = AddMatch(world, 90);
        Check(replacement.Slot == stale.Entity.Slot && !world.IsAlive(stale.Entity), "The fixture did not reuse an entity slot.");

        Row[] rows = Capture(world);
        Check(rows[^1].Entity == replacement, "The replacement is not at the tail of the captured intersection.");
        Position[] values = Results(rows);
        // Supplying the current revision isolates generation validation from the stale-version check.
        Reject("previous generation in the tail", world, world.Revision, [.. rows.AsSpan(0, 3), stale], values);
        Apply(world, rows, values);
    }

    private static void EmptyAndDisposed()
    {
        using var world = new World();
        ulong revision = world.Revision;
        Check(world.TryApplyQueryResults<Position, Velocity>(revision, [], []) && world.Revision == revision,
            "An empty world changed revision or rejected an empty query.");
        var lonePosition = world.Create();
        var position = new Position(1, 2, 3);
        world.Add(lonePosition, position);
        var loneVelocity = world.Create();
        var velocity = new Velocity(4, 5, 6);
        world.Add(loneVelocity, velocity);
        revision = world.Revision;
        Check(Capture(world).Length == 0 && world.TryApplyQueryResults<Position, Velocity>(revision, [], []) &&
            world.Revision == revision && world.Get<Position>(lonePosition) == position && world.Get<Velocity>(loneVelocity) == velocity,
            "Two nonempty pools with no intersection did not remain unchanged.");

        AddMatch(world, 8);
        Row[] rows = Capture(world);
        Position[] values = Results(rows);
        world.Dispose();
        revision = world.Revision;
        Check(!world.TryApplyQueryResults<Position, Velocity>(revision, rows, values) &&
            !world.TryApplyQueryResults<Position, Velocity>(revision, [], []) && world.Revision == revision,
            "A disposed world accepted a batch or advanced revision.");
    }

    private static void RevisionLimit()
    {
        using var world = new World();
        Seed(world, 3);
        Row[] rows = Capture(world);
        Position[] values = Results(rows);
        var set = typeof(World).GetProperty(nameof(World.Revision))!.GetSetMethod(nonPublic: true)!;
        ulong exact = ulong.MaxValue - (ulong)rows.Length;
        set.Invoke(world, [exact + 1]);
        Reject("revision overflow at the tail", world, world.Revision, rows, values);
        set.Invoke(world, [exact]);
        Apply(world, rows, values);
        Check(world.Revision == ulong.MaxValue, "An exact-fit batch did not finish at the revision limit.");
        rows = Capture(world);
        Reject("nonempty batch at revision limit", world, world.Revision, rows, Results(rows));
    }

    private static void QueryReentry()
    {
        using var world = new World();
        Seed(world, 3);
        Row[] rows = Capture(world);
        Position[] values = Results(rows);
        ulong revision = world.Revision;
        int rejections = 0;
        world.Read<Position, Velocity>((Entity _, in Position _, in Velocity _) => Reenter());
        Check(rejections == rows.Length && world.Revision == revision && Capture(world).SequenceEqual(rows),
            "The read callback did not preserve the query guard.");
        world.Query<Position, Velocity>((Entity _, ref Position _, in Velocity _) => Reenter());
        Check(rejections == 2 * rows.Length && world.Revision == revision + 1 && Capture(world).SequenceEqual(rows),
            "The writable callback changed data or added more than its normal query revision.");
        Apply(world, rows, values);

        void Reenter()
        {
            try { world.TryApplyQueryResults<Position, Velocity>(world.Revision, rows, values); }
            catch (InvalidOperationException) { ++rejections; return; }
            throw new InvalidOperationException("Writing from a query callback did not raise InvalidOperationException.");
        }
    }

    private static void Reject(string reason, World world, ulong revision, ReadOnlySpan<Row> rows,
        ReadOnlySpan<Position> values, CancellationToken token = default)
    {
        ulong before = world.Revision;
        Row[] contents = Capture(world);
        Check(!world.TryApplyQueryResults<Position, Velocity>(revision, rows, values, token), $"Accepted {reason}.");
        Check(world.Revision == before && Capture(world).SequenceEqual(contents), $"Rejecting {reason} performed a partial write.");
    }

    private static void Apply(World world, Row[] rows, Position[] values)
    {
        ulong revision = world.Revision;
        Check(world.TryApplyQueryResults<Position, Velocity>(revision, rows, values), "Rejected an exact query snapshot.");
        Check(world.Revision == revision + (ulong)rows.Length, "A successful batch did not add one revision per row.");
        for (int i = 0; i < rows.Length; ++i)
            Check(world.Get<Position>(rows[i].Entity) == values[i] && world.Get<Velocity>(rows[i].Entity) == rows[i].Second,
                $"Batch row {i} changed the wrong element or modified its velocity.");
    }

    private static Row[] Capture(World world)
    {
        var rows = new List<Row>();
        world.Read<Position, Velocity>((Entity entity, in Position position, in Velocity velocity) =>
            rows.Add(new Row(entity, position, velocity)));
        return rows.ToArray();
    }

    private static Position[] Results(Row[] rows) => rows.Select((row, index) =>
        new Position(row.First.X + 100 + index, row.First.Y + index, row.First.Z - 1)).ToArray();

    private static Entity Seed(World world, int matches)
    {
        for (int i = 0; i < matches; ++i) AddMatch(world, i);
        var unmatched = world.Create();
        world.Add(unmatched, new Position(200, 201, 202));
        return unmatched;
    }

    private static Entity AddMatch(World world, int seed)
    {
        var entity = world.Create();
        world.Add(entity, new Position(seed, seed + 1, seed + 2));
        world.Add(entity, new Velocity(seed + 3, seed + 4, seed + 5));
        return entity;
    }
}
