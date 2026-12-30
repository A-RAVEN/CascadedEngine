# 用工程 C# 定义视口绘制

工程在 `GameScripts.dll` 中实现 `IGameScript`，按需同时实现 `IProjectRendering`。宿主加载一代游戏程序集时调用一次 `RegisterPipelines`，可按需分别为 `ViewportPurpose.Preview`（编辑器 SceneView）与 `ViewportPurpose.Game`（编辑器试玩 / 独立播放器 `CascadedPlayer.exe`）注册管线工厂；未注册的视口显示空背景，场景与玩法仍可更新。

---

## 推荐入口：`RegisterGraph`（宿主自动提交 `GPUGraph`）

现代 2D/3D 工程与可选包（如 `Packages/RuntimeUI` 的 `RuntimeUiGpuRenderer`）**一律推荐使用 `RegisterGraph`**。每个有效尺寸的视口在回调 `IViewportPipeline.Render(ViewportFrame frame)` 中可直接读取：

- `frame.Graph`：宿主为本帧创建的 `GPUGraph`，在其中追加 `RenderPass` / `ComputePass`；
- `frame.Color`：当前视口颜色目标的 `ImageHandle`；
- `frame.Device`：底层 `CRenderBackend` 借用句柄，用于查询已挂载的工程着色器、创建参数结构、缓冲与离屏纹理；
- `frame.Width` / `frame.Height` / `frame.Navigation` / `frame.GetSceneSnapshot()`：视口尺寸、统一指针与键盘导航输入，以及该视口独立的场景快照。

> **重要约定**：在 `RegisterGraph` 回调内**禁止**手动调用 `device.SubmitGraph(...)` 或 `ExecuteGraph(...)` 提交 `frame.Graph`——宿主在 `Render` 返回 `true` 后统一提交并呈现。返回 `false`、抛出异常或提交失败时，宿主将记录 `frame.Diagnostic` 并在该视口显示空背景，不影响其他视口。

```csharp
using Scripting.Generated.Graph;
using Scripting.Managed;

public sealed class GameProject : IGameScript, IProjectRendering
{
    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }

    public void RegisterPipelines(RenderPipelines pipelines)
    {
        pipelines.RegisterGraph(ViewportPurpose.Preview, () => new MyViewportPipeline());
        pipelines.RegisterGraph(ViewportPurpose.Game, () => new MyViewportPipeline());
    }
}

public sealed class MyViewportPipeline : IViewportPipeline
{
    public bool Render(ViewportFrame frame)
    {
        // 1. 先向 frame.Graph 录制清屏与场景绘制 Pass（写入 frame.Color）
        frame.Graph.Rast(RenderPass.New(
            frame.Color,
            AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0.10f, 0.14f, 0.22f, 1.0f))));

        // 2. 如需叠加 RuntimeUI，直接在同一 frame.Graph 末尾调用 uiRenderer.RenderOverlay(frame, ui)
        //    不需要、也不允许手动提交 frame.Graph
        return true;
    }

    public void Dispose()
    {
        // 在此处释放自建的 GPUBuffer / GPUTexture / RuntimeUiGpuRenderer 等 GPU 资源
    }
}
```

### 资源生命周期与热重载状态

- 在 `IViewportPipeline.Dispose()` 中释放自建 GPU 资源；视口销毁、停止试玩或脚本热重载换代时，宿主会在 GPU 完成使用后安全调用 `Dispose()`。
- 需要跨脚本热重载保留编辑相机视角等状态时，可同时实现 `IViewportReloadState`，以纯字节数组序列化/恢复自定义状态。

---

## 旧入口与适用范围：`Register`（手动 `SubmitGraph`）

引擎仍向后兼容早期 `pipelines.Register(purpose, () => ...)` 入口（供存量旧测试与最小内联三角形路径使用）：

- 使用 `Register` 注册的回调中，**不可访问** `frame.Graph`、`frame.Color` 与 `frame.Device`（访问将抛出 `InvalidOperationException`），只能使用早期的 `frame.Clear` / `frame.AddTrianglePass` / `ScriptRenderGraph` 辅助接口并在回调内显式调用 `device.SubmitGraph(...)`。
- 若工程需要录制自定义 `GPUGraph` Pass、采样离屏 `GPUTexture` 或接入 `RuntimeUiGpuRenderer`（`RenderOverlay` / `RenderToTarget`），**必须使用 `RegisterGraph`**。

---

## 构建与运行（外部 SDK 与仓内示例）

- **使用独立 Engine SDK（推荐）**：参阅同级文档 `SDK-Quickstart.md` 与 `RuntimeUI.md`，使用 `tools/cascaded_project.py new|build` 与 `tools/export_standalone.py` 完成新建、双后端着色器编译及便携式 `CascadedPlayer.exe` 导出。
- **仓内参考示例**（位于引擎源码仓 `Samples/` 目录）：
  - `Samples/Empty`：最小玩法入口（无自定义管线与工程 Shader）；
  - `Samples/TwoPass2D`：基于 `RegisterGraph` 的双 Pass 2D 渲染（离屏纹理写入 + 后处理采样）；
  - `Samples/Mesh3D`：3D 网格深度绘制、透视相机与 SceneView 观察相机；
  - `Samples/PhysicsSandbox3D`：3D 物理（`Jolt`）+ 音效（`Audio`）+ 实时中文 HUD 与暂停菜单（`RuntimeUI`）。
