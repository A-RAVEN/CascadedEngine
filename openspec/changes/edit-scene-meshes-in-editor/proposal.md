## Why

现有 SceneCodec 能保存和加载场景文件，运行时能按引用绘制网格。编辑器和游戏还需要通过同一个资源键取得场景定义，并各自创建可修改的实例。生产 ImGui 编辑器的 SceneView 仍显示固定三角形。

## What Changes

- 首先将 `SceneAsset` 接入 C# 资源工厂和 `AssetDatabase`。例如 `Levels/Town.scene` 标识一份可保存的场景定义，沿用 SceneCodec 的 v1/v2 JSON，保留实体 UUID、组件值和网格、着色器引用。
- 从同一资源分别实例化可修改的 `Scene`。编辑器持有编辑副本，游戏按需激活自己的副本。显式保存编辑实例后，新打开的实例读取新版本。
- 在 ImGui 编辑器通过资产条目打开场景资源，用现有 C# 场景绘制路径将编辑实例输出到 SceneView。空场景显示背景。
- 从资产浏览器选中已导入的 OBJ，点击“添加到场景”，创建引用实际网格产物的实体并选中它。Inspector 提供 Position 的 X、Y、Z 数值输入。
- 提供保存、关闭和重开入口。编辑后的实体 UUID、网格资源键与位置通过现有 SceneCodec 往返，双后端验收同时检查存盘数据和实际视图。
- 更新原先要求绿底红三角与占位 Inspector 的生产壳规范，保留原有布局、页签、跨图采样和窗口交互验收。

## Capabilities

### New Capabilities

- `editor-scene-editing` 规定场景文档、网格放置、实体选择、位置编辑和存盘往返。

### Modified Capabilities

- `csharp-asset-layer` 规定 SceneAsset 按键注册、加载、实例化和显式保存的契约，以及历史场景的兼容性。
- `editor-imgui-shell` 将生产 SceneView 与 Inspector 接到编辑文档，并更新视觉验收。
- `editor-asset-browser` 为所选源文件增加场景操作，扩展现有编辑器协议。
- `editor-imgui-framework` 为原生 Inspector 增加一个经 CodeGen 投影的数值输入控件。
- `editor-agent-control` 将遮挡时截图的采样判据更新为已打开场景中的网格和背景。

## Non-goals

拖放、Gizmo、完整 Hierarchy、空间父子关系、相机导航、玩法预览和通用组件检查器留给后续 change。资源引用可从场景定义读取，完整打包和通用依赖追踪另行排期。编辑器首版从已有场景资源进入，含已保存的空场景。

## Impact

涉及 `ImGuiEditorShell`、CEF 资产面板及其协议、`IImGui` 的生成绑定、C# 场景渲染和 GPUBackendTester。沿用场景 v1/v2 和 CAMH 网格格式。需要真实面板的验收通过显式桌面入口运行。
