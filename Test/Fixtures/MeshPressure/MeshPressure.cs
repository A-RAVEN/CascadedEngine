using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Numerics;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D;

internal static class MeshPressure
{
    internal enum Stage { Setup, Sync, Collect, Snapshot, Prepare, Schedule, Execute, Wait, Publish, Group, Batches, Rast, Release }

    internal const int FrameCount = 105;
    internal static readonly string Output = Environment.GetEnvironmentVariable("CASCADED_MESH_PRESSURE_CSV");
    internal static readonly bool Wait = Environment.GetEnvironmentVariable("CASCADED_MESH_PRESSURE_WAIT") == "1";
    private static readonly int Count = int.Parse(
        Environment.GetEnvironmentVariable("CASCADED_MESH_PRESSURE_OBJECTS"), CultureInfo.InvariantCulture);
    private static readonly int Columns = (int)Math.Ceiling(Math.Sqrt(Count));
    private static readonly int Rows = (Count + Columns - 1) / Columns;
    private static readonly long[] Times = new long[13];
    private static readonly string[] Lines = new string[FrameCount + 1];
    private static Scene scene;
    private static StandardMaterial material;
    private static long timestamp, allocated;

    internal static int Frame { get; private set; } = -1;
    internal static int RawUploads, TypedUploads, Draws, TypedDraws, Idle, Returned, Committed;
    internal static int Status, Error;
    internal static uint Submissions;

    private static void Position(float offset)
    {
        for (int i = 0; i < Count; ++i)
            Position(i, offset);
    }

    private static void Position(int i, float offset) =>
        scene.Entities[i].Transform.Position = SceneValues.Vec(
            -.9f + (i % Columns + .5f + offset) * 1.8f / Columns,
            -.9f + (i / Columns + .5f) * 1.8f / Rows, .4f);

    internal static Scene Start(Scene input)
    {
        string phase = Environment.GetEnvironmentVariable("CASCADED_SCENE_MESH_PHASE");
        if (phase == null) return input;
        if (Frame < 0 && phase != "create")
            throw new InvalidOperationException("Mesh pressure must start at the create frame");
        if (++Frame >= FrameCount)
            throw new InvalidOperationException("Unexpected extra mesh pressure frame");
        if (Frame == 0)
        {
            const string key = "Bench/Material0.mat";
            scene = Scene.Create("Mat07");
            material = (StandardMaterial)AssetDatabase.Current.Create("material.standard", key);
            for (int i = 0; i < Count; ++i)
            {
                var entity = scene.AddEntity("Cell");
                entity.Id = new Guid(i + 1, 0, 0, new byte[8]).ToString();
                entity.MeshRenderer = MeshRenderer.FromMesh(
                    "Shaders/SceneColor", SceneValues.Vec(1, 1, 1), "Models/Diamond.mesh");
                entity.Transform.Scale = SceneValues.Vec(.79f / Columns, 1.25f / Rows, 1);
                entity.AddComponent(new StandardSurface { Material = new AssetRef<StandardMaterial>(key) });
            }
            Position(0);
        }
        if (Frame is >= 21 and <= 37 or >= 87 and <= 102)
            Position(Frame % 2 == 0 ? .12f : -.12f);
        if (Frame is >= 39 and <= 54) material.Albedo = new Vector4(1, Frame % 2, 0, 1);
        if (Frame is >= 55 and <= 70) material.Albedo = new Vector4(Frame % 2, 1, 0, 1);
        if (Frame is 71 or 72) Position(0, Frame == 71 ? .12f : -.12f);

        RawUploads = TypedUploads = Draws = TypedDraws = Idle = Returned = Committed = 0;
        Status = Error = -1;
        Submissions = 0;
        Array.Clear(Times);
        allocated = GC.GetAllocatedBytesForCurrentThread();
        timestamp = Stopwatch.GetTimestamp();
        return scene;
    }

    internal static void Mark(Stage stage)
    {
        long now = Stopwatch.GetTimestamp();
        Times[(int)stage] += now - timestamp;
        timestamp = now;
    }

    internal static void End()
    {
        if (Frame < 0) return;
        Mark(Stage.Release);
        long bytes = GC.GetAllocatedBytesForCurrentThread() - allocated;
        Lines[Frame + 1] = FormattableString.Invariant(
            $"{Frame},{RawUploads},{TypedUploads},{Draws},{TypedDraws},{Idle},{Returned},{Committed},{Status},{Error},{Submissions},{bytes},")
            + string.Join(",", Times);
        if (Frame == FrameCount - 1)
        {
            Lines[0] = "frame,raw,typed,draws,typedDraws,idle,returned,commit,status,error,submissions,allocated," +
                "setup,sync,collect,snapshot,prepare,schedule,execute,wait,publish,group,batches,rast,release";
            File.WriteAllLines(Output, Lines);
            File.WriteAllText(Output + ".freq", Stopwatch.Frequency.ToString(CultureInfo.InvariantCulture));
        }
    }
}
