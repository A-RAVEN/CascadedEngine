using System;
using System.Collections.Generic;
using System.Linq;
using Cascaded.Ecs;

internal static partial class Program
{
    private readonly record struct Surface<T>(int X);
    private readonly record struct Hidden;
    private readonly record struct Tint(int X);

    private static void MultiReadIntersections()
    {
        var random = new Random(1703);
        // The first four rows always intersect. Add single-type decoys to control pool sizes.
        for (int smallest = -1; smallest < 4; ++smallest)
        {
            using var world = new World();
            var rows = new Dictionary<Entity, (int Id, int Mask)>();
            for (int i = 0; i < 4; ++i) rows.Add(world.Create(), (i, 15));
            for (int i = 0; i < 4; ++i)
            {
                rows.Add(world.Create(), (10 + i, 1 << i));
                if (i != smallest) rows.Add(world.Create(), (20 + i, 1 << i));
            }
            var entities = rows.Keys.ToArray();
            void Fill<T>(int bit, Func<int, T> value) where T : unmanaged
            {
                random.Shuffle(entities);
                foreach (var key in entities)
                    if ((rows[key].Mask & bit) != 0) world.Add(key, value(rows[key].Id + bit * 100));
            }
            Fill(1, x => new Position(x));
            Fill(2, x => new Velocity(x));
            Fill(4, x => new Surface<int>(x));
            Fill(8, x => new Surface<float>(x));
            var full = rows.Keys.Take(4).ToArray();
            world.Add(full[0], new Hidden());
            world.Add(full[1], default(Tint));
            world.Add(full[2], new Tint(42));

            void Verify()
            {
                var revision = world.Revision;
                foreach (int mask in new[] { 7, 15, 5, 9 })
                {
                    var expected = rows.Where(r => (r.Value.Mask & mask) == mask)
                        .ToDictionary(r => r.Key, r => r.Value.Id);
                    var visible = expected.Where(r => r.Value != 0).ToDictionary(r => r.Key,
                        r => r.Value switch { 1 => 0, 2 => 42, _ => -1 });
                    void Check(Entity key, int x, int y, int z, int w)
                    {
                        Equal(true, expected.Remove(key, out int id));
                        Equal(id + 100, x);
                        Equal(id + ((mask & 2) != 0 ? 200 : 100), y);
                        Equal(id + ((mask & 4) != 0 ? 400 : 800), z);
                        if (mask is 9 or 15) Equal(id + 800, w);
                        if (world.Has<Hidden>(key)) return;
                        Equal(true, visible.Remove(key, out int color));
                        Equal(color, world.TryGet<Tint>(key, out var tint) ? tint.X : -1);
                    }
                    if (mask == 7)
                        world.Read<Position, Velocity, Surface<int>>(
                            (Entity e, in Position p, in Velocity v, in Surface<int> a) => Check(e, p.X, v.X, a.X, 0));
                    else if (mask == 15)
                        world.Read<Position, Velocity, Surface<int>, Surface<float>>(
                            (Entity e, in Position p, in Velocity v, in Surface<int> a, in Surface<float> b) =>
                                Check(e, p.X, v.X, a.X, b.X));
                    else if (mask == 5)
                        world.Read<Position, Surface<int>, Position>(
                            (Entity e, in Position p, in Surface<int> a, in Position again) => Check(e, p.X, again.X, a.X, 0));
                    else
                        world.Read<Position, Surface<float>, Position, Surface<float>>(
                            (Entity e, in Position p, in Surface<float> a, in Position q, in Surface<float> b) =>
                                Check(e, p.X, q.X, a.X, b.X));
                    Equal(0, expected.Count);
                    Equal(0, visible.Count);
                }
                Equal(revision, world.Revision);
            }
            Verify();
            world.Remove<Surface<int>>(full[2]);
            rows[full[2]] = (2, 11);
            Verify();
            world.Destroy(full[1]);
            rows.Remove(full[1]);
            var next = world.Create();
            Equal(full[1].Slot, next.Slot);
            Equal(false, full[1] == next);
            world.Add(next, new Position(130));
            world.Add(next, new Velocity(230));
            world.Add(next, new Surface<int>(430));
            rows.Add(next, (30, 7));
            Verify();
            world.Add(next, new Surface<float>(830));
            rows[next] = (30, 15);
            Verify();
        }

        using var empty = new World();
        void CheckEmpty()
        {
            var before = empty.Revision;
            empty.Read<int, byte, long>(static (Entity e, in int a, in byte b, in long c) => throw new Exception());
            empty.Read<int, byte, long, short>(static (Entity e, in int a, in byte b, in long c, in short d) => throw new Exception());
            Equal(before, empty.Revision);
        }
        var left = empty.Create();
        var right = empty.Create();
        empty.Add(left, 1);
        empty.Add(left, (byte)2);
        empty.Add(left, (short)3);
        CheckEmpty();
        empty.Add(right, 4L);
        CheckEmpty();
        empty.Remove<long>(right);
        CheckEmpty();
    }

    private static void MultiReadGuards()
    {
        foreach (bool four in new[] { false, true })
        {
            using var world = new World();
            var key = world.Create();
            world.Add(key, 1);
            world.Add(key, 2L);
            world.Add(key, (byte)3);
            world.Add(key, new Hidden());
            var revision = world.Revision;
            var rows = new[] { new QueryRow<int, long>(key, 1, 2L) };
            bool Apply() => world.TryApplyQueryResults<int, long>(revision, rows, new[] { 7 });
            void Protected()
            {
                Throws<InvalidOperationException>(() => world.Create());
                Throws<InvalidOperationException>(() => world.Destroy(key));
                Throws<InvalidOperationException>(() => world.Add(key, 4f));
                Throws<InvalidOperationException>(() => world.Set(key, 5));
                Throws<InvalidOperationException>(() => world.Remove<byte>(key));
                Throws<InvalidOperationException>(() => world.Query<int, long>(
                    static (Entity e, ref int a, in long b) => a++));
                Throws<InvalidOperationException>(() => Apply());
                Throws<InvalidOperationException>(world.Dispose);
            }
            void Read(bool useFour, Action visit)
            {
                if (useFour) world.Read<int, long, byte, Hidden>(
                    (Entity e, in int x, in long y, in byte z, in Hidden h) => visit());
                else world.Read<int, long, byte>((Entity e, in int x, in long y, in byte z) => visit());
            }
            var failure = new ApplicationException();
            Equal(failure, Throws<ApplicationException>(() => Read(four, () =>
            {
                Protected();
                int calls = 0;
                Read(!four, () => { Protected(); calls++; });
                Equal(1, calls);
                Protected();
                Equal(failure, Throws<ApplicationException>(() => Read(!four, () => throw failure)));
                Protected();
                throw failure;
            })));
            Equal(revision, world.Revision);
            Equal(1, world.Get<int>(key));
            Equal(false, world.Has<float>(key));
            Equal(true, Apply());
            int after = 0;
            Read(four, () => { Equal(7, world.Get<int>(key)); after++; });
            Equal(1, after);
            world.Dispose();
            Throws<ObjectDisposedException>(() => Read(four, () => { }));
        }
    }
}
