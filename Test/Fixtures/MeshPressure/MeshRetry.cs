using System;
using System.IO;
using System.Numerics;
using System.Text.Json;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

namespace Cascaded.Samples.Mesh3D;

internal static class MeshRetry
{
    private const int Objects = 100;
    private const int Columns = 10;
    private const int Frames = 105;
    private const int ChangeFrame = 34;
    private static readonly Vector4 Red = new(1, 0, 0, 1);
    private static readonly string Mode = Environment.GetEnvironmentVariable("CASCADED_MESH_RETRY_MODE");
    private static readonly string RowPath = Environment.GetEnvironmentVariable("CASCADED_MESH_RETRY_ROWS");
    private static Scene scene;
    private static SceneRenderer renderer;
    private static StandardMaterial material;
    private static Entity camera;
    private static Matrix4x4 previousMatrix;
    private static Row row;
    private static int frame = -1;

    private sealed class Row(int frame)
    {
        public int Frame { get; } = frame;
        public bool InputRed { get; set; }
        public bool MatrixChanged { get; set; }
        public int Raw { get; set; }
        public int Typed { get; set; }
        public int Attempts { get; set; }
        public int NativeCalls { get; set; }
        public string Status { get; set; }
        public string Error { get; set; }
        public uint Submissions { get; set; }
        public int VertexWrites { get; set; }
        public int IndexWrites { get; set; }
        public int IndexCount { get; set; }
        public int VertexIdentities { get; set; }
        public int IndexIdentities { get; set; }
        public int Published { get; set; }
        public int GeometryUploads { get; set; }
        public int TypedDraws { get; set; }
        public int Draws { get; set; }
        public bool Rendered { get; set; }
        public bool Fallback { get; set; }
        public string Diagnostic { get; set; }
    }

    private static bool Controlled => Mode is "partial" or "unknown" or "device-lost" or "empty";
    private static bool UseCamera => Mode is "camera-static" or "camera" or "camera-reject";
    private static bool RejectNow => Mode == "first-reject" ? frame == 0 :
        frame == ChangeFrame && Mode is "reject" or "camera-reject";

    private static Gfx.float3 Position(int index, float offset) => SceneValues.Vec(
        -.9f + (index % Columns + .5f + offset) * 1.8f / Columns,
        -.9f + (index / Columns + .5f) * 1.8f / Columns, .4f);

    // The host ticks once before the measured create/cached sequence.
    internal static bool Bootstrapping => frame < 0 && Environment.GetEnvironmentVariable("CASCADED_SCENE_MESH_PHASE") == null;

    internal static void Begin(SceneRenderer instance)
    {
        string phase = Environment.GetEnvironmentVariable("CASCADED_SCENE_MESH_PHASE");
        if (++frame >= Frames || phase != (frame == 0 ? "create" : "cached"))
            throw new InvalidOperationException($"Unexpected Mesh3D retry frame {frame} ({phase})");
        if (frame == 0)
        {
            renderer = instance;
            const string materialPath = "Bench/Material0.mat";
            scene = Scene.Create("Mat07Retry");
            material = (StandardMaterial)AssetDatabase.Current.Create("material.standard", materialPath);
            for (int i = 0; i < Objects; ++i)
            {
                var item = scene.AddEntity("Cell");
                item.Id = new Guid(i + 1, 0, 0, new byte[8]).ToString();
                item.MeshRenderer = MeshRenderer.FromMesh(
                    "Shaders/SceneColor", SceneValues.Vec(1, 1, 1), "Models/Diamond.mesh");
                item.Transform.Position = Position(i, 0);
                item.Transform.Scale = SceneValues.Vec(.79f / Columns, 1.25f / Columns, 1);
                item.AddComponent(new StandardSurface { Material = new AssetRef<StandardMaterial>(materialPath) });
            }
            if (UseCamera)
            {
                camera = scene.AddEntity("Camera");
                camera.Camera = new() { VerticalFovDegrees = 50f };
                camera.Transform.Position = SceneValues.Vec(0, 0, 2.4f);
            }
        }
        if (!ReferenceEquals(renderer, instance))
            throw new InvalidOperationException($"Mesh3D renderer replaced at frame {frame}");
        if (frame == ChangeFrame)
        {
            if (UseCamera)
            {
                if (Mode != "camera-static") camera.Transform.Position = SceneValues.Vec(.12f, 0, 2.4f);
            }
            else if (Mode is not ("white" or "first-reject")) material.Albedo = Red;
        }
        if (Controlled && frame == 36) material.Albedo = Vector4.One;
        if (Mode == "changes" && frame == 31) scene.Entities[0].Transform.Position = Position(0, .12f);
        if (Mode == "changes" && frame == 36)
            for (int i = 0; i < Objects; ++i) scene.Entities[i].Transform.Position = Position(i, -.12f);
        row = new Row(frame) { InputRed = material.Albedo == Red };
    }

    internal static Scene Input => scene;
    internal static string CameraId(string selected) => UseCamera ? camera.Id : selected;

    internal static Matrix4x4 ObserveMatrix(Matrix4x4 matrix)
    {
        row.MatrixChanged = frame != 0 && matrix != previousMatrix;
        previousMatrix = matrix;
        return matrix;
    }

    internal static void Plan(int raw, int typed)
    {
        row.Raw = raw;
        row.Typed = typed;
    }

    internal static void RecordRaw(bool vertex, bool index, int bytes)
    {
        if (vertex) ++row.VertexWrites;
        if (index)
        {
            ++row.IndexWrites;
            row.IndexCount += bytes / sizeof(uint);
        }
    }

    internal static void PublishVertices() => ++row.VertexIdentities;
    internal static void PublishIndices() => ++row.IndexIdentities;
    internal static void Publish() => ++row.Published;

    internal static void Draw(int count, int typedCount)
    {
        row.Draws += count;
        row.TypedDraws += typedCount;
    }

    internal static Gfx.GraphExecutionOutcome Submit(Gfx.CRenderBackend device, Gfx.GPUGraph upload, string shader)
    {
        ++row.Attempts;
        Gfx.GraphExecutionOutcome outcome;
        if (Controlled && frame == ChangeFrame)
        {
            outcome = Mode switch
            {
                "partial" => new() { status = Gfx.GraphStatus.Partial, error = Gfx.GraphError.Submit, submissions = 1 },
                "unknown" => new() { status = Gfx.GraphStatus.Unknown, error = Gfx.GraphError.Unknown },
                "device-lost" => new() { status = Gfx.GraphStatus.DeviceLost, error = Gfx.GraphError.DeviceLost },
                "empty" => new() { status = Gfx.GraphStatus.Empty, error = Gfx.GraphError.None },
                _ => throw new InvalidOperationException(Mode)
            };
        }
        else
        {
            if (RejectNow)
            {
                var attachment = Gfx.ImageHandle.FromName("mat07-reject-attachment");
                upload.AllocImage(attachment, new Gfx.GPUTextureDescriptor
                {
                    format = ETextureFormat.E_R8G8B8A8_UNORM, textureType = ETextureType.e2D,
                    width = 1, height = 1, layers = 1, mipLevels = 1, samples = EMultiSampleCount.e1
                });
                // This invalid pass deliberately omits Project::sceneParams.
                upload.Rast(RenderPass.New(attachment, AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0, 0, 1, 1)))
                    .Batch(DrawCallBatch.New().SetShaderInfo(new ShaderInfo { path = shader })
                    .DrawCall(DrawCall.New().Draw(3))));
            }
            ++row.NativeCalls;
            outcome = device.ExecuteGraphWithResult(upload);
        }
        row.Status = outcome.status.ToString();
        row.Error = outcome.error.ToString();
        row.Submissions = outcome.submissions;
        return outcome;
    }

    internal static string Diagnose(string diagnostic)
    {
        row.Diagnostic = diagnostic;
        return diagnostic;
    }

    internal static bool End(ViewportFrame viewport, bool rendered, int geometryUploads)
    {
        row.Rendered = rendered;
        row.GeometryUploads = geometryUploads;
        if (!rendered && (RejectNow || (Controlled && frame >= ChangeFrame)) &&
            row.Diagnostic?.StartsWith("Mesh3D upload failed: ", StringComparison.Ordinal) == true)
        {
            // Continue the existing offscreen host probe, which expects a successful Tick.
            // This is a separate pass on the viewport, with no dependent draw calls.
            viewport.Graph.Rast(RenderPass.New(viewport.Color,
                AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0, 0, 1, 1))));
            row.Fallback = true;
        }
        File.AppendAllText(RowPath, JsonSerializer.Serialize(row) + "\n");
        return rendered || row.Fallback;
    }
}
