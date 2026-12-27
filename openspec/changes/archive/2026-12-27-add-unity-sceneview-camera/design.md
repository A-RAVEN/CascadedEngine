## Context

当前编辑器 `SceneView` 走 `IMGUIContext::DrawSceneView` → `imgui_display::SceneViewRect`（CodeGen 纯标量镜像）→ `ImGuiEditorShell.DrawSceneView` → `ViewportFrame.Pointer` → `Samples/Mesh3D/CAResources/Game/EditorSceneCamera.cs`。现有 `SceneViewRect` 仅传递 5 个鼠标标量（`orbitX/Y`、`panX/Y`、`zoom`），没有键盘轴、帧时间 `deltaSeconds`、Alt 轨道、左键点击位置、状态标志位，也没有将编辑器当前选中实体 UUID 透传给预览视口。

引擎架构明确规定（`project-render-pipelines` 规范）：宿主与 `Scripting.Managed` 必须保持**维度无关**，不得内嵌 3D Renderer 或 3D 相机；跨模块边界严禁破坏接口封装。

## Goals / Non-Goals

**Goals:**
- 在不新增 `IImGui` 虚方法、不泄露 3D 概念给宿主的前提下，通过纯标量 `SceneViewRect` 与 `ViewportFrame` 补齐 Unity 风格视口导航所需的全部原始输入与焦点状态。
- 在可选 3D C# 代码与 `Samples/Mesh3D` 中实现与 `3D-01` 数学约定完全一致的 Unity 风格自由 `SceneView` 相机：右键自由视角 + `WASD/QE` 自由飞行 + `Shift/Ctrl` 变速 + 右键滚轮调速、`Alt+左键` 绕点环绕、中键平移、滚轮缩放、`F` 键聚焦选中实体、以及版本化热重载状态保存。
- 严格隔离焦点：当文本输入框或非 SceneView 面板持有输入焦点时，按键绝不误触相机。
- 顺便在 `SceneViewRect` 中提供视口局部像素坐标（`pointerX`/`pointerY`）与左键点击标志位（`LeftClicked`），为 `3D-06` 射线拾取复用同一份绑定面。

**Non-Goals:**
- 不实现平台原生隐藏光标 / `SetCursorPos` 无限回中拖拽。
- 不实现正交/透视视口切换按钮或右上角坐标轴 Gizmo。
- 不在 `Scripting.Managed` 内置 3D 相机实现（仅提供维度无关的 `ViewportNavigation` / `SelectedEntityId` 契约）。

## Decisions

1. **纯标量扩展 `imgui_display::SceneViewRect`（零新增 `IImGui` 虚方法）**：
   - 保留既有字段及顺序，在尾部追加纯标量字段：
     - `float altOrbitX, altOrbitY;`（`Alt + 左键` 在 SceneView 上开始的拖拽增量）
     - `float moveRight, moveUp, moveForward;`（`D-A`、`E-Q`、`W-S` 归一化输入，仅在右键漫游激活且 `!io.WantTextInput` 时非零）
     - `float deltaSeconds;`（来自 `ImGui::GetIO().DeltaTime`，夹紧至 `[0.0f, 0.1f]` 防止卡顿大步长飞出场景）
     - `float pointerX, pointerY;`（相对 SceneView 内容区左上角的局部物理像素坐标）
     - `uint32_t navFlags;`（位掩码：`Hovered = 1<<0`、`Focused = 1<<1`、`RightHeld = 1<<2`、`FastModifier = 1<<3`、`SlowModifier = 1<<4`、`FrameSelectedPressed = 1<<5`、`LeftClicked = 1<<6`）
   - 理由：`CodeGen.exe` 原生支持标准布局纯标量记录并生成 `static_assert` 布局对拍，零新 ABI 槽位；同时复用 `Tools/CodeGen/check_bindings.py` 校验。
2. **严格的焦点与手势状态机（`IMGUIContext.cpp`）**：
   - 右键在 SceneView 内容区按下时调用 `ImGui::SetWindowFocus()` 并置右键漫游状态为 true，直至松开右键或窗口不可见；仅在该状态激活且 `!io.WantTextInput` 时采集 `WASD/QE`、`Shift`/`Ctrl` 与右键滚轮；
   - `Alt + 左键` 仅在按下瞬间检测到 `io.KeyAlt` 且悬停内容区时激活，互斥于普通左键点击（`LeftClicked` 要求左键按下并释放于内容区、非 `Alt`、非右键激活、拖拽位移小于阈值如 4px）；
   - `FrameSelectedPressed`（`F` 键）仅在 `ImGui::IsKeyPressed(ImGuiKey_F, false)` 且 `(hovered || windowFocused)` 且 `!io.WantTextInput` 时置位一帧。
3. **托管契约向后兼容（`ProjectRendering.cs` & `ImGuiEditorShell.cs`）**：
   - 保留 `ViewportFrame.Pointer`（旧 5 字段）不变，新增只读结构体 `ViewportNavigation` 与 `ViewportFrame.Navigation` 属性，以及 `ViewportFrame.SelectedEntityId`（仅 `ViewportPurpose.Preview` 传入 `EditorSceneDocument.Selection`，无选中或 `Game` 视口返回 `null`）。
4. **眼点/焦点一致的 Unity 相机数学（复用 `3D-01`）**：
   - 沿用 `3D-01` 右手 Y 向上、相机局部朝 `-Z` 约定；内部状态维护 `center`、`yaw`、`pitch`（夹紧 `[-1.55, 1.55]`）、`distance`、`radius`、`flySpeed`（默认由场景尺度派生并夹紧至 `[0.5f, 200f]`）。
   - **右键自由视角**：先求当前 `eye = center + forwardBack * distance`，旋转 `yaw/pitch` 后按新朝向与 `WASD/QE` 移动 `eye`，再反算 `center = eye - newBack * distance`。如此一来，从自由飞行无缝切到 `Alt+左键` 环绕或滚轮缩放时，画面零跳变。
   - **右键 + 滚轮**：`flySpeed = Clamp(flySpeed * Exp(0.15f * wheel), 0.5f, 200f)`，不改变 `distance`。
   - **`Alt+左键`**：固定 `center` 旋转 `yaw/pitch`；中键按视角平面比例平移 `center`；非右键滚轮按指数缩放 `distance`。
   - **`F` 键聚焦**：若 `SelectedEntityId` 命中含网格或有效位姿的实体，计算该实体的世界 AABB（无网格实体取其世界位置配默认半径），更新 `center` 与 `distance` 并保持当前 `yaw`/`pitch` 不变；无选中实体时回退聚焦全场景。
   - **热重载状态**：`SaveViewportState` 使用带魔数与版本号的新格式（如 40 字节含 `flySpeed`），`RestoreViewportState` 同时兼容旧 32 字节载荷。

## Risks / Trade-offs

- **ImGui 文本输入与快捷键冲突** → C++ 侧显式检查 `!io.WantTextInput`，并在测试中覆盖文本输入激活态下 `WASD/F` 均零位移的负例。
- **高延迟帧导致飞行过冲** → C++ 侧与相机侧双重夹紧 `deltaSeconds` 上限（如 `0.1f`）并对非有限值归零。
- **拖拽移出主窗口边界** → 本期不引入 OS 鼠标回中（避免无头/自动化测试环境下劫持桌面光标），由 ImGui `IsMouseDown` 保持拖拽连续直至松手，作为明确范围边界记录。
