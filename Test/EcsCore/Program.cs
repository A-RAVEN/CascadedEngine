using System;
using System.Collections.Generic;
using Cascaded.Ecs;

internal static partial class Program
{
    private readonly record struct Position(int X);
    private readonly record struct Velocity(int X);

    private sealed class ModelEntity(Entity handle)
    {
        public Entity Handle { get; } = handle;
        public Dictionary<Type, int> Components { get; } = new();
    }

    private static void Main()
    {
        HandlesAndComponents();
        CompareRandomOperationsWithModel();
        QueryIntersection();
        QueryGuardsAndRevision();
        MultiReadIntersections();
        MultiReadGuards();
        Console.WriteLine("6 ECS core tests passed.");
    }

    private static void HandlesAndComponents()
    {
        using var world = new World();
        Entity first = world.Create();
        Entity middle = world.Create();
        Entity last = world.Create();
        world.Add(first, new Position(10));
        world.Add(middle, new Position(20));
        world.Add(last, new Position(30));
        world.Add(middle, new Velocity(7));

        world.Destroy(middle);
        Entity replacement = world.Create();
        Equal(middle.Slot, replacement.Slot);
        Equal(false, middle == replacement);
        Equal(false, world.IsAlive(default));
        Equal(false, world.IsAlive(middle));
        Equal(true, world.IsAlive(replacement));
        Equal(false, world.Has<Position>(replacement));
        Equal(false, world.TryGet(replacement, out Velocity removedVelocity));
        Equal(default, removedVelocity);
        Equal(10, world.Get<Position>(first).X);
        Equal(30, world.Get<Position>(last).X);
        Equal(2, world.Count<Position>());
        Equal(0, world.Count<Velocity>());
        Equal(true, world.Capacity<Position>() >= world.Count<Position>());

        using var other = new World();
        Entity otherFirst = other.Create();
        Equal(first.Slot, otherFirst.Slot);
        Equal(false, world.IsAlive(otherFirst));
        Equal(false, other.IsAlive(first));

        ulong revision = world.Revision;
        ulong otherRevision = other.Revision;
        foreach (Entity invalid in new[] { middle, otherFirst, default })
        {
            Throws<InvalidOperationException>(() => world.Get<Position>(invalid));
            Throws<InvalidOperationException>(() => world.Has<Position>(invalid));
            Throws<InvalidOperationException>(() => world.TryGet<Position>(invalid, out _));
            Throws<InvalidOperationException>(() => world.Add(invalid, new Position(5)));
            Throws<InvalidOperationException>(() => world.Set(invalid, new Position(5)));
            Throws<InvalidOperationException>(() => world.Remove<Position>(invalid));
            Throws<InvalidOperationException>(() => world.Destroy(invalid));
        }

        Throws<InvalidOperationException>(() => world.Add(last, new Position(5)));
        Throws<InvalidOperationException>(() => world.Get<Position>(replacement));
        Throws<InvalidOperationException>(() => world.Set(replacement, new Position(5)));
        Throws<InvalidOperationException>(() => world.Remove<Position>(replacement));
        Equal(revision, world.Revision);
        Equal(otherRevision, other.Revision);
        Equal(30, world.Get<Position>(last).X);

        world.Remove<Position>(last);
        Equal(false, world.Has<Position>(last));
        world.Add(last, new Position(31));
        world.Set(last, new Position(32));
        Equal(true, world.TryGet(last, out Position value));
        Equal(32, value.X);

        world.Dispose();
        Equal(true, world.IsDisposed);
        Equal(false, world.IsAlive(first));
        Throws<ObjectDisposedException>(() => world.Get<Position>(first));
        Throws<ObjectDisposedException>(() => world.Destroy(first));
        Throws<ObjectDisposedException>(() => world.Create());
        revision = world.Revision;
        world.Dispose();
        Equal(revision, world.Revision);
    }

    private static void CompareRandomOperationsWithModel()
    {
        using var world = new World();
        var random = new Random(76109);
        var entities = new List<ModelEntity>();
        var retired = new List<Entity>();

        for (int step = 0; step < 3_000; step++)
        {
            int operation = random.Next(10);
            if (entities.Count == 0 || operation < 3)
            {
                entities.Add(new ModelEntity(world.Create()));
            }
            else
            {
                int index = random.Next(entities.Count);
                ModelEntity entity = entities[index];
                if (operation == 3)
                {
                    world.Destroy(entity.Handle);
                    retired.Add(entity.Handle);
                    entities.RemoveAt(index);
                }
                else if (random.Next(2) == 0)
                {
                    ChangeComponent(world, entity, new Position(random.Next()), item => item.X, operation);
                }
                else
                {
                    ChangeComponent(world, entity, new Velocity(random.Next()), item => item.X, operation);
                }
            }

            if (retired.Count > 0)
                Equal(false, world.IsAlive(retired[random.Next(retired.Count)]));

            int positions = 0;
            int velocities = 0;
            var expectedMatches = new Dictionary<Entity, (int, int)>();
            foreach (var entity in entities)
            {
                Equal(true, world.IsAlive(entity.Handle));
                bool hasPosition = entity.Components.TryGetValue(typeof(Position), out int x);
                bool hasVelocity = entity.Components.TryGetValue(typeof(Velocity), out int v);
                Equal(hasPosition, world.TryGet(entity.Handle, out Position position));
                Equal(hasVelocity, world.TryGet(entity.Handle, out Velocity velocity));
                Equal(x, position.X);
                Equal(v, velocity.X);
                if (hasPosition)
                    positions++;
                if (hasVelocity)
                    velocities++;
                if (hasPosition && hasVelocity)
                    expectedMatches.Add(entity.Handle, (x, v));
            }

            Equal(positions, world.Count<Position>());
            Equal(velocities, world.Count<Velocity>());
            world.Read<Position, Velocity>((Entity handle, in Position position, in Velocity velocity) =>
            {
                Equal(true, expectedMatches.Remove(handle, out var expected));
                Equal(expected, (position.X, velocity.X));
            });
            Equal(0, expectedMatches.Count);
        }

        foreach (Entity entity in retired)
            Equal(false, world.IsAlive(entity));
    }

    private static void ChangeComponent<T>(World world, ModelEntity entity, T value, Func<T, int> getValue, int operation)
        where T : unmanaged
    {
        var components = entity.Components;
        if (operation < 7)
        {
            if (components.TryAdd(typeof(T), getValue(value)))
                world.Add(entity.Handle, value);
            else
                Throws<InvalidOperationException>(() => world.Add(entity.Handle, value));
        }
        else if (operation == 7)
        {
            if (components.Remove(typeof(T)))
                world.Remove<T>(entity.Handle);
            else
                Throws<InvalidOperationException>(() => world.Remove<T>(entity.Handle));
        }
        else if (components.ContainsKey(typeof(T)))
        {
            components[typeof(T)] = getValue(value);
            world.Set(entity.Handle, value);
        }
        else
        {
            Throws<InvalidOperationException>(() => world.Set(entity.Handle, value));
        }
    }

    private static void QueryIntersection()
    {
        using var world = new World();
        var first = world.Create();
        var second = world.Create();
        var positionOnly = world.Create();
        var velocityOnly = world.Create();
        world.Add(first, new Position(10));
        world.Add(second, new Position(20));
        world.Add(positionOnly, new Position(30));
        world.Add(velocityOnly, new Velocity(4));
        world.Query<Position, Velocity>((Entity _, ref Position _, in Velocity _) =>
            throw new Exception("The disjoint pools have no matches."));

        world.Add(second, new Velocity(2));
        world.Add(first, new Velocity(1));
        var visited = new HashSet<Entity>();
        void Move(Entity entity, ref Position position, in Velocity velocity)
        {
            Equal(true, visited.Add(entity));
            position = new Position(position.X + velocity.X);
        }

        // Grow and shrink opposite pools to exercise both choices of the smaller pool.
        world.Add(world.Create(), new Velocity(5));
        world.Query<Position, Velocity>(Move);
        Equal(true, visited.SetEquals(new[] { first, second }));
        visited.Clear();

        world.Remove<Velocity>(second);
        world.Remove<Velocity>(velocityOnly);
        world.Query<Position, Velocity>(Move);
        Equal(true, visited.SetEquals(new[] { first }));
        Equal(12, world.Get<Position>(first).X);
        Equal(22, world.Get<Position>(second).X);
        Equal(30, world.Get<Position>(positionOnly).X);
        Equal(1, world.Get<Velocity>(first).X);
    }

    private static void QueryGuardsAndRevision()
    {
        using var world = new World();
        ulong revision = world.Revision;
        world.Query<Position, Velocity>((Entity _, ref Position _, in Velocity _) =>
            throw new Exception("An empty world has no matches."));
        Equal(++revision, world.Revision);
        Entity entity = world.Create();
        Equal(++revision, world.Revision);
        world.Add(entity, new Position(10));
        Equal(++revision, world.Revision);
        world.Add(entity, new Velocity(2));
        Equal(++revision, world.Revision);
        world.Set(entity, new Velocity(3));
        Equal(++revision, world.Revision);

        Throws<ArgumentException>(() => world.Query<Position, Position>((Entity _, ref Position _, in Position _) => { }));
        Equal(revision, world.Revision);

        var failure = new ApplicationException("callback failure");
        var thrown = Throws<ApplicationException>(() => world.Query<Position, Velocity>(
            (Entity handle, ref Position position, in Velocity velocity) =>
            {
                Equal(entity, handle);
                Throws<InvalidOperationException>(() => world.Create());
                Throws<InvalidOperationException>(() => world.Destroy(handle));
                Throws<InvalidOperationException>(() => world.Add(handle, 42));
                Throws<InvalidOperationException>(() => world.Remove<Velocity>(handle));
                Throws<InvalidOperationException>(() => world.Set(handle, new Velocity(8)));
                Throws<InvalidOperationException>(() => world.Dispose());
                Throws<InvalidOperationException>(() => world.Query<Position, Velocity>(
                    (Entity _, ref Position _, in Velocity _) => { }));
                world.Read<Position, Position>((Entity nested, in Position first, in Position second) =>
                {
                    Equal(handle, nested);
                    Equal(first, second);
                });
                Equal(revision, world.Revision);
                Equal(10, world.Get<Position>(handle).X);
                Equal(3, velocity.X);
                position = new Position(13);
                throw failure;
            }));
        Equal(failure, thrown);
        Equal(++revision, world.Revision);
        Equal(13, world.Get<Position>(entity).X);
        Equal(false, world.Has<int>(entity));

        Throws<ApplicationException>(() => world.Read<Position, Velocity>(
            (Entity handle, in Position position, in Velocity velocity) =>
            {
                Throws<InvalidOperationException>(() => world.Set(handle, new Position(0)));
                throw failure;
            }));
        Equal(revision, world.Revision);
        world.Remove<Velocity>(entity);
        Equal(++revision, world.Revision);
        world.Add(entity, new Velocity(4));
        Equal(++revision, world.Revision);
        world.Query<Position, Velocity>((Entity _, ref Position position, in Velocity velocity) =>
            position = new Position(position.X + velocity.X));
        Equal(++revision, world.Revision);
        Equal(17, world.Get<Position>(entity).X);
        world.Destroy(entity);
        Equal(++revision, world.Revision);
    }

    private static T Throws<T>(Action action) where T : Exception
    {
        try
        {
            action();
        }
        catch (T exception)
        {
            return exception;
        }

        throw new Exception($"Expected {typeof(T).Name}.");
    }

    private static void Equal<T>(T expected, T actual)
    {
        if (!EqualityComparer<T>.Default.Equals(expected, actual))
            throw new Exception($"Expected {expected}, got {actual}.");
    }
}
