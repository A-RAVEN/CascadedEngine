## Why

当前 `SceneView` 仅经 `SceneViewRect` 传递右键轨道、中键平移与滚轮缩放 5 个标量，[EditorSceneCamera.cs](file:///e:/Projects/CascadedEngine/Samples/Mesh3D/CAResources/Game/EditorSceneCamera.cs) 只支持绕固定焦点的轨道旋转，无法进行类似 Unity 的自由飞行漫游（右键按住 + `WASD/QE` + `Shift` 变速 + 滚轮调移速）、`Alt+左键` 绕点旋转和 `F` 键聚焦选中物体。搭建 3D 物理沙盒前，需要让编辑器视口具备顺手的自由导航体验，同时保持引擎宿主对视口维度的解耦。

## What Changes

- 扩展维度无关的 `imgui_display::SceneViewRect` 纯标量导航输入与托管侧 `ViewportFrame` 契约：新增 `Alt+左键` 轨道增量、视口飞行移动轴（`A/D`、`Q/E`、`S/W`）、帧间隔 `deltaSeconds`、视口内指针局部坐标（`pointerX`/`pointerY`）、状态标志位（`Hovered`/`Focused`/`RightHeld`/`FastModifier`/`SlowModifier`/`FrameSelectedPressed`/`LeftClicked`）以及 `ViewportFrame.SelectedEntityId`（仅预览视口提供当前选中实体 UUID），并保持既有 `ViewportPointer` 与绑定校验完全向后兼容。
- 在 `IMGUIContext` 中严格隔离键盘输入：仅在 SceneView 可见且 `!io.WantTextInput` 时采集飞行与聚焦按键（`WASD/QE` 仅在右键漫游激活期间生效），避免 Inspector、Console 或 CEF 资产浏览器输入文本时误触相机移动。
- 在可选 3D C# 代码与 `Samples/Mesh3D` 中实现基于 `3D-01` 已验证数学约定的 Unity 风格自由 `SceneView` 相机控制器：右键按住自由视角（绕眼点旋转并同步焦点，切回环绕/缩放不跳变）+ `WASD/QE` 自由飞行 + `Shift`/`Ctrl` 变速 + 右键滚轮指数调飞行速度；`Alt+左键` 绕焦点环绕；中键平移；非右键滚轮缩放；`F` 键聚焦选中物体世界包围盒（无选中时回退全场景）；热重载状态保存兼容升级并保留飞行速度。
- 新增纯 CPU 单元测试覆盖全手势/速度/聚焦/隔离/热重载往返，以及双后端（Vulkan / D3D12）SceneView 像素与输入隔离回归。

## Non-goals

- 不在 `Scripting.Managed` 或 C++ 核心中内嵌 3D 渲染器或 3D 相机（保持 `project-render-pipelines` 维度无关契约，空工程与纯 2D 工程零 3D 依赖）。
- 不新增 `IImGui` 虚方法或平台原生指针锁定/隐藏系统光标驱动（保持纯标量 `SceneViewRect` 过界）。
- 不在本 change 内实现正交/透视视口切换按钮、视口轴向 Gizmo 控件或左键射线拾取（拾取归 `3D-06`）。

## Capabilities

### New Capabilities

- `sceneview-free-camera`: 维度无关的编辑器视口导航输入扩展与 Unity 风格 3D 自由 SceneView 相机交互契约。

### Modified Capabilities

无（对既有 `editor-imgui-docking-sceneview` 与 `project-render-pipelines` 均为纯加法兼容扩展，不改变既有场景要求）。

## Impact

- `3D-01b`（前置：`3D-01` `verify-3d-math-conventions`）。
- 涉及 `IMGUIContext/header/IMGUIContext/IImGui.h`、`IMGUIContext/IMGUIContext.cpp`、`Tools/CodeGen/check_bindings.py`、`Scripting/Managed/ProjectRendering.cs`、`Scripting/Managed/Editor/ImGuiEditorShell.cs`、`Samples/Mesh3D/CAResources/Game/{EditorSceneCamera,SceneRenderer}.cs` 与新增 CPU/GPU 回归用例。
- 同时通过 `SceneViewRect` 中的 `pointerX`/`pointerY`/`LeftClicked` 为 `3D-06` 视口射线拾取预留同一份绑定面，避免 `IImGui` 绑定二次改动。
