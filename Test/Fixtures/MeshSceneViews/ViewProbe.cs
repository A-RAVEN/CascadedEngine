using System;
using System.IO;
using System.Linq;
using Cascaded.Ecs;
using Scripting.Managed;
using Scripting.Managed.Scene;
using Handle = Cascaded.Ecs.Entity;

namespace Cascaded.Samples.Mesh3D;

// Added only to the acceptance project. Sample rows come from the live World,
// not a second projection of the input JSON.
internal sealed partial class MeshView
{
    internal readonly string Ticket = Guid.NewGuid().ToString("N");
    internal string Rows()
    {
        string Row(string id)
        {
            Handle entity = entities[id];
            var x = World.Get<Pose>(entity).Model.M41;
            var geo = World.TryGet<Geometry>(entity, out var g) ? g.Index.ToString() : "-";
            string tint = World.TryGet<Tint>(entity, out var t) ? FormattableString.Invariant($"{t.Color.X},{t.Color.Y},{t.Color.Z}") : "-";
            return FormattableString.Invariant($"{id}:{x}:{geo}:{tint}");
        }
        return $"{ViewVersion.Name}|{Ticket}|{document}|{string.Join(";", entities.Keys.Order().Select(Row))}";
    }

    internal void CheckRetired(Handle[] old)
    {
        if (old.Any(World.IsAlive) || !World.IsDisposed || entities.Count != 0)
            throw new Exception("outgoing view survived");
        Probe.Log($"retired {Ticket} {old.Length}");
    }
}

internal static class Probe
{
    internal static void Log(string line) => File.AppendAllText(Environment.GetEnvironmentVariable("CA_VIEW_LOG"), line + "\n");
    internal static void RemoveCheck()
    {
        var snapshot = new Scene();
        using var view = new MeshView();
        var item = snapshot.AddEntity("first");
        item.AddComponent(new Tint());
        view.Sync(snapshot, 33);
        if (!view.TryFind(item.Id, out var old) || !view.World.Has<Tint>(old)) throw new Exception("missing initial entity");
        snapshot.Entities.Remove(item);
        view.Sync(snapshot, 33);
        if (view.TryFind(item.Id, out _) || view.World.IsAlive(old) || view.World.Count<Pose>() != 0 || view.World.Count<Tint>() != 0)
            throw new Exception("stale entity");
        snapshot.Entities.Add(item);
        view.Sync(snapshot, 33);
        if (!view.TryFind(item.Id, out var replacement) || replacement == old) throw new Exception("revived old entity");
        view.Sync(snapshot, 34);
        if (!view.TryFind(item.Id, out var next) || next == replacement || view.World.IsAlive(replacement))
            throw new Exception("same UUID crossed document");
        Log("removed and switched");

        var overlap = new Scene();
        using var order = new MeshView();
        var a = overlap.AddEntity("A");
        var b = overlap.AddEntity("B");
        var c = overlap.AddEntity("C");
        a.MeshRenderer = MeshPrimitives.Triangle("Shaders/SceneColor", SceneValues.Vec(1,0,0));
        b.MeshRenderer = MeshPrimitives.Triangle("Shaders/SceneColor", SceneValues.Vec(0,1,0));
        c.MeshRenderer = MeshPrimitives.Triangle("Shaders/SceneColor", SceneValues.Vec(0,0,1));
        if (!order.Read(overlap, 35).Select(x => x.Source.Id).SequenceEqual(new[]{a.Id,b.Id,c.Id}))
            throw new Exception("initial draw order");
        overlap.Entities.Remove(a);
        var after = order.Read(overlap, 35).ToArray();
        if (!after.Select(x => x.Source.Id).SequenceEqual(new[]{b.Id,c.Id}) ||
            after[0].Color != System.Numerics.Vector3.UnitY || after[1].Color != System.Numerics.Vector3.UnitZ)
            throw new Exception("draw order changed after removal");
        Log("ordered B C");
    }

    internal static void Trial(MeshView view)
    {
        Log("trial " + view.Rows());
        if (ViewVersion.Name == "Reject") throw new Exception("view-trial-rejected");
    }

    private static string start;
    internal static void Play(MeshView view, Scene copy)
    {
        if (start != view.Ticket)
        {
            start = view.Ticket;
            Log("start " + view.Rows());
        }
        var target = copy.Entities[0];
        if (!view.TryFind(target.Id, out var entity)) throw new Exception("no playable entity");
        var model = view.World.Get<Pose>(entity).Model;
        model.M41 = 0;
        view.World.Set(entity, new Pose(model));
        target.Transform.Position = SceneValues.Vec(view.World.Get<Pose>(entity).Model.M41, 0, 0);
        Environment.SetEnvironmentVariable("CA_VIEW_SESSION", view.Ticket);
    }
}
