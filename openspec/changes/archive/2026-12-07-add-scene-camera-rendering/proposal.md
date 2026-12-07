## Why

场景网格已经可以放置和保存。现在编辑器无法绕到物体侧面观察旋转，前后交叠的网格也缺少深度遮挡。游戏与 SceneView 都需要用自己的观察位置，绘制同一份世界坐标几何。

## What Changes

- 在 C# 实体上增加可选的透视 Camera，使用实体 Transform 的位置和旋转。游戏按当前场景实例的实体 UUID 指定观察相机。
- 扩展版本化场景格式，支持相机随 SceneAsset 保存、重载和独立实例化。已有 v1/v2 场景继续可读、可编辑。
- 让场景绘制入口显式接收视图与目标。局部网格经模型、观察和投影矩阵绘制；不透明对象共享该视图的颜色和深度附件，跨着色器分组保留前序结果。
- 给 SceneView 配置独立观察相机，支持绕点旋转、平移与拉近拉远。用两个 GPU 后端的离屏读回和最终编辑器视图验证同一场景。

## Capabilities

### New Capabilities

- `scene-camera-rendering` 定义显式视图、透视参数、局部网格绘制及不透明深度合成的可观察行为。

### Modified Capabilities

- `csharp-scene` 扩展实体与版本化序列化契约，将已有的 Position/Scale 绘制约定扩展为完整模型变换与视图输入。
- `editor-scene-editing` 增加独立编辑器观察相机的操作、输入归属和文档隔离要求。

## Non-goals

正交投影、材质资产、灯光、阴影、透明排序和屏幕后处理留给后续需求。首版相机创作入口为 C#；编辑器沿用现有的实体选择与 Position 检查器。

## Impact

主要改动位于 `Scripting/Managed/Scene`、`NativeRenderSugar.cs`、编辑器 SceneView 和场景用 Slang shader。沿用 SceneAsset、GPUGraph、现有 C# 绑定及 Vulkan/D3D12 后端；窗口呈现、编辑器纹理与 quiet 离屏宿主继续使用各自的目标。
