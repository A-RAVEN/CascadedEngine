## Why

当前编辑器在打开文档时直接构造 SceneRenderer，运行时在场景更新中提交网格绘制。即使只做 2D，项目也继承了一套 3D 绘制策略。工程已经能从 C# 提交 GPU 图，现在需要由工程决定是否绘制以及如何绘制。

## What Changes

- **BREAKING** 移除引擎和通用模板中的场景 Renderer、后备绘制和隐式注册。无管线是一种可运行、可编辑的正常状态。
- 工程显式提供预览与游戏使用的绘制入口；宿主交付视口和输出目标，工程决定数据、相机、坐标、pass、附件和 shader。
- 把现有网格绘制及其相机、材质约定移入单独选择的 3D 示例。用独立的纯 2D 工程验证样例隔离。
- 将此前工作区中 ScriptRenderBackend.Current 的公开入口和游戏程序集双后端提交验收纳入本批基线。

## Capabilities

### New Capabilities

- `project-render-pipelines` — 工程显式注册、视口输出、空态、卸载与样例隔离。

### Modified Capabilities

- `csharp-scene` — 解开活动场景更新与固定网格绘制，限定旧网格兼容入口的适用范围。
- `scene-camera-rendering` — 将透视相机、局部网格和深度行为限定到显式选择的 3D 示例。
- `editor-scene-editing` — 文档编辑与预览解耦，观察相机与网格预览归选择这些能力的项目。
- `editor-imgui-docking-sceneview` — 视口隔离和同帧合成适用于任意项目画面。
- `editor-scene-play` — 试玩副本与输入隔离继续有效，游戏画面由工程注册驱动。
- `editor-window-panel` — WebView 壳接入同一预览入口，内置三角形改为显式测试夹具。
- `editor-game-script-reload` — 绘制注册与脚本、编解码器和工厂同代际提交或回退。
- `csharp-asset-layer` — CAMH v1 布局由资产格式定义，移除对引擎 SceneRenderer 常量的依赖。
- `editor-imgui-shell` — SceneView 仅合成工程提供的当前帧。
- `shader-library-mounts` — 允许空工程省略 Project 库，场景 shader 的兼容行为由选择相应管线的工程提供。

## Non-goals

本批不建设通用 2D 精灵或 3D 材质框架，不重写 ECS 或场景文件格式。Shader 文件监听和运行中换库已有独立排期。

## Impact

涉及 Scripting.Managed、GameScripts 的装载与重载、SceneRuntime、ImGuiEditorShell、GPU 图与现有双后端验收。保留设备后端和编辑器自有 ImGui 合成。
