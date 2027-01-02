using System;
using System.Collections.Generic;
using System.Numerics;
using Cascaded.Animation;
using Cascaded.Jolt;
using Cascaded.Math3D;
using Cascaded.Rendering;
using Cascaded.RuntimeUI;
using Scripting.Managed;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.ActionVerticalSlice3D;

/// <summary>
/// Single-graph PBR renderer for both viewports:
/// - Preview: SceneViewCamera3D orbit camera; edit-mode idle skinned preview (or live gameplay pose while playing).
/// - Game: third-person follow camera + RuntimeUI HUD / pause overlay appended inside the same frame graph.
/// Static arena meshes (MeshRenderer + PbrMaterialBinding) and the hero skinned draw (CollectSkinnedDraws)
/// share Pass 1 (main directional shadow) and Pass 2 (forward PBR) with steady-state extraSubmits == 0.
/// </summary>
internal sealed class ActionSliceRenderer : IViewportPipeline, IDisposable
{
    private const int JointCount = ActionSliceSkeleton.JointCount;

    private readonly ActionSliceProject project;
    private readonly ViewportPurpose purpose;
    private readonly ForwardPbrRenderer renderer;
    private readonly RuntimeUiGpuRenderer uiRenderer = new();
    private readonly SceneViewCamera3D previewCamera = new();
    private readonly Matrix4x4[] frameSkin = new Matrix4x4[JointCount];
    private readonly Matrix4x4[] frameBoneWorlds = new Matrix4x4[JointCount];
    private ForwardPbrCamera currentCamera = new(new Vector3(0f, 3.05f, 10.3f), new Vector3(0f, 1.3f, 5.5f), Vector3.UnitY, 55f, 0.1f, 200f);
    private Matrix4x4 frameModel = Matrix4x4.Identity;
    private bool frameHasSkinnedDraw;
    private int generation = -1;
    private bool previewFitted;
    private bool previewTried;
    private bool previewReady;
    private Skeleton previewSkeleton;
    private AnimationClip previewIdle;
    private string previewHeroMeshKey = ActionSliceAnimGraph.HeroMeshKey;
    private string previewHeroEntityId;
    private JointLocalPose[] previewLocalPose;
    private Matrix4x4[] previewWorlds;
    private Matrix4x4[] previewSkin;
    private float previewClock;
    private bool disposed;

    public ActionSliceRenderer(ActionSliceProject project, ViewportPurpose purpose)
    {
        this.project = project;
        this.purpose = purpose;
        renderer = new ForwardPbrRenderer
        {
            ClearColor = new Vector3(0.33f, 0.48f, 0.68f),
            CameraProvider = (frame, scene) => currentCamera,
            CollectSkinnedDraws = CollectSkinnedDraws,
        };
    }

    public bool Render(ViewportFrame frame)
    {
        if (disposed) return true;
        var scene = frame.GetSceneSnapshot();
        if (generation != frame.DocumentGeneration)
        {
            generation = frame.DocumentGeneration;
            previewFitted = false;
        }

        float dt = frame.Navigation.DeltaSeconds > 0f
            ? MathF.Min((float)frame.Navigation.DeltaSeconds, 0.1f)
            : 1f / 60f;

        if (frame.Purpose == ViewportPurpose.Preview)
        {
            if (!previewFitted && frame.Height > 0)
            {
                previewCamera.Frame(
                    Bounds3D.FromCenterHalfExtents(new Vector3(0.7f, 1.25f, 4.0f), new Vector3(2.6f, 1.8f, 2.4f)),
                    (float)frame.Width / frame.Height, resetOrientation: true);
                // Orbit to a three-quarter view from above the hero's right shoulder so the arena floor,
                // 20deg ramp, pillar and the hero's cast shadow are all on-screen in the default docked SceneView.
                previewCamera.Navigate(new CameraNavigationInput(0, 0, -44, 72, 0, 0, 0, 0, 0, 0, 0, false, false, false, false), frame.Height);
                previewFitted = true;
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
            if (!ActionSliceGameState.TryGetCamera(out currentCamera))
                currentCamera = new ForwardPbrCamera(new Vector3(0f, 3.05f, 10.3f), new Vector3(0f, 1.3f, 5.5f), Vector3.UnitY, 55f, 0.1f, 200f);
        }

        bool liveSkin = ActionSliceGameState.CopySkin(frameSkin, out frameModel);
        if (!liveSkin)
        {
            UpdateEditPreview(scene, dt);
        }
        frameHasSkinnedDraw = liveSkin || previewReady;

        EmitActionDebugOverlays(frame, scene, liveSkin);

        if (!renderer.Render(frame))
            return false;

        if (frame.Purpose == ViewportPurpose.Game)
        {
            return project.RenderPlayUiOverlay(
                frame, uiRenderer,
                renderer.LastExtraUploadSubmissions,
                uiRenderer.LastExtraUploadSubmissions,
                renderer.LastDrawCount,
                renderer.LastSkinnedDrawCount,
                renderer.LastShadowEnabled,
                renderer.LastShaderStructAllocations);
        }
        return true;
    }

    private void EmitActionDebugOverlays(ViewportFrame frame, Scene scene, bool liveSkin)
    {
        var opts = frame.DebugDrawOptions;
        var draw = frame.DebugDraw;
        if (!opts.Enabled || draw == null) return;

        bool hasLiveBones = ActionSliceGameState.CopyDebugOverlay(
            frameBoneWorlds,
            out Matrix4x4 liveModel,
            out bool ikValid,
            out Vector3 leftIkWorld,
            out Vector3 rightIkWorld,
            out bool hasLiveCapsule,
            out Vector3 liveCapCenter,
            out float liveCapRadius,
            out float liveCapHalfHeight);

        if (opts.ShowSkeletons)
        {
            Matrix4x4[] bones = hasLiveBones ? frameBoneWorlds : (previewReady ? previewWorlds : null);
            Matrix4x4 model = hasLiveBones ? liveModel : frameModel;
            Skeleton skel = previewSkeleton ?? ActionSliceSkeleton.CreateReferenceSkeleton();
            if (bones != null && skel != null && bones.Length >= skel.JointCount)
            {
                var boneColor = new Vector4(0.95f, 0.85f, 0.18f, 0.95f);
                var jointColor = new Vector4(0.20f, 0.95f, 0.85f, 0.95f);
                for (int j = 0; j < skel.JointCount; ++j)
                {
                    Vector3 childWorld = Vector3.Transform(bones[j].Translation, model);
                    draw.DrawCross(childWorld, 0.08f, jointColor, overlay: true);
                    int parent = skel.ParentIndices != null && j < skel.ParentIndices.Length ? skel.ParentIndices[j] : -1;
                    if (parent >= 0 && parent < skel.JointCount)
                    {
                        Vector3 parentWorld = Vector3.Transform(bones[parent].Translation, model);
                        draw.DrawLine(parentWorld, childWorld, boneColor, overlay: true);
                    }
                }
            }
            if (ikValid)
            {
                var ikColor = new Vector4(1.0f, 0.25f, 0.85f, 1.0f);
                draw.DrawCross(leftIkWorld, 0.24f, ikColor, overlay: true);
                draw.DrawCross(rightIkWorld, 0.24f, ikColor, overlay: true);
            }
        }

        if (opts.ShowColliders)
        {
            var colColor = new Vector4(0.18f, 0.95f, 0.35f, 0.90f);
            if (hasLiveCapsule)
            {
                draw.DrawCapsule(liveCapCenter, liveCapRadius, liveCapHalfHeight, Quaternion.Identity, colColor);
            }
            else if (scene?.Entities != null)
            {
                var registry = SceneComponentRegistry.Active;
                foreach (var entity in scene.Entities)
                {
                    if (entity?.Transform == null || registry == null) continue;
                    if (entity.TryGetComponent(out CharacterMotor3D motor, registry))
                    {
                        Vector3 pos = SceneTransformMath.ToVector3(entity.Transform.Position);
                        draw.DrawCapsule(pos, motor.Radius, motor.HalfHeight, Quaternion.Identity, colColor);
                        break;
                    }
                }
            }
        }
    }

    private void CollectSkinnedDraws(ViewportFrame frame, Scene scene, List<ForwardPbrSkinnedDraw> list)
    {
        if (disposed || !frameHasSkinnedDraw) return;
        string meshKey = previewReady ? previewHeroMeshKey : ActionSliceAnimGraph.HeroMeshKey;
        list.Add(new ForwardPbrSkinnedDraw(
            meshKey,
            null,
            frameModel,
            ActionAnimAssets.HeroMaterialAssetRef,
            new ReadOnlyMemory<Matrix4x4>(frameSkin, 0, JointCount)));
    }

    /// <summary>
    /// Edit-mode / non-playing preview: samples the Idle clip every frame with a single-pass
    /// EvaluateComponentSpace -> ComputeSkinMatricesFromComponentSpace (no AnimDebugRegistry provider).
    /// </summary>
    private void UpdateEditPreview(Scene scene, float dt)
    {
        if (scene == null) return;
        if (!previewTried)
        {
            previewTried = true;
            try
            {
                var registry = SceneComponentRegistry.Active;
                Entity hero = null;
                if (registry != null && registry.Find(SkinnedMeshRenderer.ComponentId) != null)
                {
                    foreach (var e in scene.Entities)
                    {
                        if (e == null) continue;
                        if (e.TryGetComponent<SkinnedMeshRenderer>(out _, registry))
                        {
                            hero = e;
                            break;
                        }
                    }
                }
                if (hero != null)
                {
                    previewHeroEntityId = hero.Id;
                    var assets = ActionAnimAssets.Load(scene, hero, registry);
                    if (assets.Skeleton != null && assets.Skeleton.JointCount == JointCount && assets.Idle != null)
                    {
                        previewSkeleton = assets.Skeleton;
                        previewIdle = assets.Idle;
                        previewHeroMeshKey = assets.HeroMeshKey;
                        previewLocalPose = new JointLocalPose[JointCount];
                        previewWorlds = new Matrix4x4[JointCount];
                        previewSkin = new Matrix4x4[JointCount];
                        AnimationSampler.FillBindPose(previewSkeleton, previewLocalPose);
                        previewReady = true;
                    }
                }
            }
            catch (Exception ex)
            {
                Console.Error.WriteLine($"[ActionVerticalSlice3D][Preview] skinned preview init failed: {ex.Message}");
                previewReady = false;
            }
        }
        if (!previewReady) return;

        previewClock += dt;
        float duration = previewIdle.Duration > 0f ? previewIdle.Duration : 1f;
        float t = previewClock % duration;
        AnimationSampler.SampleClip(previewIdle, previewSkeleton, t, previewLocalPose);
        ActionSliceRig.EvaluatePoseWithFootIk(
            previewSkeleton, previewLocalPose, previewWorlds, previewSkin,
            ikEnabled: false, default, default, default, weight: 0f);
        Array.Copy(previewSkin, frameSkin, JointCount);

        Entity heroEntity = !string.IsNullOrEmpty(previewHeroEntityId) ? scene.Entities.Find(e => e?.Id == previewHeroEntityId) : null;
        if (heroEntity?.Transform != null)
        {
            var tr = heroEntity.Transform;
            frameModel = SceneTransformMath.CreateModelMatrix(
                SceneTransformMath.ToVector3(tr.Position),
                SceneTransformMath.ToVector3(tr.Rotation),
                SceneTransformMath.ToVector3(tr.Scale));
        }
        else
        {
            frameModel = Matrix4x4.Identity;
        }
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed = true;
        renderer.Dispose();
    }
}
