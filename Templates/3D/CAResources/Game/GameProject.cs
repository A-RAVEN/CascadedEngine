using System;
using System.Numerics;
using Cascaded.Math3D;
using Cascaded.Rendering;
using Scripting.Managed;
using Scripting.Managed.Scene;

public sealed class GameProject : IGameScript, IProjectRendering, IProjectSceneComponents
{
    public void RegisterSceneComponents(SceneComponentRegistry registry)
    {
        RenderingSceneComponents.Register(registry);
    }

    public void RegisterPipelines(RenderPipelines registrations)
    {
        ForwardPbrPipelines.Register(
            registrations,
            () => new Template3DPipeline(ViewportPurpose.Preview),
            () => new Template3DPipeline(ViewportPurpose.Game));
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}

internal sealed class Template3DPipeline : IViewportPipeline, IViewportReloadState
{
    private readonly ViewportPurpose purpose;
    private readonly ForwardPbrRenderer renderer;
    private readonly SceneViewCamera3D previewCamera = new();
    private ForwardPbrCamera currentCamera = new(new Vector3(4.2f, 3.2f, 5.8f), new Vector3(0.4f, 0.5f, 0f), Space3D.Up, 55f, 0.1f, 200f);
    private int generation = -1;
    private bool cameraFitted;

    public Template3DPipeline(ViewportPurpose purpose)
    {
        this.purpose = purpose;
        renderer = new ForwardPbrRenderer
        {
            ClearColor = new Vector3(0.38f, 0.58f, 0.82f),
            // Preview uses the interactive SceneViewCamera3D; Game uses the scene's MainCamera entity (falling back cleanly if removed).
            CameraProvider = purpose == ViewportPurpose.Preview ? (_, _) => currentCamera : null,
        };
    }

    public byte[] SaveViewportState() => previewCamera.SaveState(generation);

    public void RestoreViewportState(byte[] bytes)
    {
        if (bytes != null && previewCamera.RestoreState(bytes, out int restored))
        {
            generation = restored;
            cameraFitted = true;
        }
    }

    public bool Render(ViewportFrame frame)
    {
        if (generation != frame.DocumentGeneration)
        {
            generation = frame.DocumentGeneration;
            cameraFitted = false;
        }

        if (purpose == ViewportPurpose.Preview)
        {
            if (!cameraFitted && frame.Height > 0)
            {
                var focus = Bounds3D.FromCenterHalfExtents(new Vector3(0f, 0.8f, 0f), new Vector3(3.5f, 2.0f, 3.5f));
                previewCamera.Frame(focus, (float)frame.Width / frame.Height, resetOrientation: true);
                previewCamera.Navigate(new CameraNavigationInput(0, 0, -45, 25, 0, 0, 0, 0, 0, 0, 0, false, false, false, false), frame.Height);
                cameraFitted = true;
            }
            var nav = frame.Navigation;
            previewCamera.Navigate(new CameraNavigationInput(
                nav.RightDragX, nav.RightDragY,
                nav.AltLeftDragX, nav.AltLeftDragY,
                nav.MiddleDragX, nav.MiddleDragY,
                nav.Wheel,
                nav.MoveRight, nav.MoveUp, nav.MoveForward,
                nav.DeltaSeconds,
                nav.RightHeld, nav.FastModifier, nav.SlowModifier, nav.FrameSelectedPressed, nav.CameraSpeed), frame.Height);
            currentCamera = new ForwardPbrCamera(
                previewCamera.Eye, previewCamera.Center, previewCamera.Up,
                previewCamera.FieldOfViewDegrees, previewCamera.NearClip, previewCamera.FarClip).Sanitized();
        }
        else
        {
            currentCamera = new ForwardPbrCamera(
                new Vector3(4.2f, 3.2f, 5.8f),
                new Vector3(0.4f, 0.5f, 0f),
                Space3D.Up, 55f, 0.1f, 200f);
        }

        return renderer.Render(frame);
    }

    public void Dispose() => renderer.Dispose();
}
