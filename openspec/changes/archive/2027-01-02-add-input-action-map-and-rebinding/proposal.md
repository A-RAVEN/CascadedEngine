# Proposal: 键鼠声明式 `InputAction` 动作映射与运行期重绑定（INPUT-01a）

## Why

在 `GAME-01` 动作垂直切片实施中暴露出当前输入系统的核心局限：`PlayerInputSnapshot` 与 `GameInput` 将具体玩法按键（`MoveForward`/`Jump`/`Sprint`/`PrimaryAttack`/`Dodge`/`PausePressed`）硬编码为宿主固定字段，每增加一种玩法操作都需要修改 `Scripting.Managed` 核心结构，且玩家与样板工程无法在运行期自定义改键或持久化键位配置。

考虑到当前无物理手柄硬件做真机验收，本 change 将原规划 `INPUT-01` 拆分为纯软件 100% 可自动化验证的第一切片 **`INPUT-01a`**：落地键鼠 `InputAction` / `InputActionMap` 声明式映射层、组合键/轴向合成、运行期重绑定与 JSON 持久化，同时预留零侵入的 `IGamepadInputProvider` 扩展点，为后续物理手柄切片 `INPUT-01b` 铺平道路。

## What Changes

1. **声明式动作映射契约（`Scripting/Managed/Input/`）**：
   - 新增纯托管类型：`InputDeviceKind`（`Keyboard` / `Mouse` / 预留 `Gamepad`）、`InputControl`（设备 + 键码，附常用 GLFW 键码与鼠标按键常量表 `InputKeys` / `InputMouseButtons`）；
   - 新增 `InputBinding`（单键绑定含可选 `InputModifiers` 修饰键 `Shift/Ctrl/Alt`、一维组合轴 `Composite1D(Negative, Positive)`、二维组合轴 `Composite2D(Up, Down, Left, Right)`）；
   - 新增 `InputActionDefinition`（`Name`、`InputActionKind`: `Button | Axis1D | Axis2D`、多绑定列表支持逻辑 OR/轴叠加）与 `InputActionMap`（JSON schema v1：`Save` 原子写盘、`LoadOrDefault` 损坏文件安全回退、`Validate`、`Rebind`、`ResetToDefaults`、`Clone`）；
   - 新增不可变逐帧查询快照 `InputActionSnapshot` 与 `InputActionState`（`ButtonState Button`、`float Axis1D`、`Vector2 Axis2D`、`bool Active`），支持按 `InputActionId` 句柄 O(1) 零 GC 查询或按名称查询，并作为纯加法属性 `Actions` 挂载于 `GameUpdateContext`。
2. **动态输入采样、运行期改键防误触发与手柄扩展接口（`Scripting.Managed`）**：
   - 扩展 `GameInput` 与 `GameSession`：在 100% 保持既有 `PlayerInputSnapshot` / `update.Input` 向后兼容（旧样板与旧单测零破坏）的同时，按当前绑定的 `InputActionMap` 动态跟踪所涉全部键盘/鼠标控制通道（复用既有 `IWindow::GetKeyTransitionCount(source, control)`，**零 C++ 绑定锁变更**）；
   - **安全改键与焦点切换语义**：运行期调用 `Rebind` / `SetActionMap` 时，对新绑定键位立刻同步游标并置 `waitForRelease = (cursor & 1) != 0`（若新键此刻正被按住，必须松开再重新按下才触发 `Pressed`，严禁产生幽灵触发），旧键若正处于 `Held` 状态则补发一次 `Released`；窗口失焦或切换目标时统一撤销所有持有态；
   - 预留 `IGamepadInputProvider` 抽象接口（按钮边沿与模拟轴采样钩子，无硬编码 XInput/原生依赖），后续接物理手柄时无需破坏任何上层 API；
   - 在 `GameSession` / `SceneRuntime` 暴露受控托管入口（`GameInputSystem.SetActionMap` / `Rebind` / `SaveOverrides` 等），供游戏脚本在启动或暂停菜单中热更新键位。
3. **样板接入与全量自动化验证**：
   - 将 `Samples/ActionVerticalSlice3D/CAResources/Game/ActionPlayerController.cs` 迁移为声明式 `ActionSliceInputMap`（`Move` 2D 组合 WASD、`Jump` Space、`Sprint` Left/Right Shift、`Attack` J + 鼠标左键、`Dodge` K + 鼠标右键、`Pause` Escape），通过 `update.Actions` 驱动玩法，支持外部用户目录 JSON 覆盖（不污染只读 `CAAssets/` 或仓库工作树），默认键位与既有 `Tools/check_action_vertical_slice.py` 100% 兼容；
   - 新增 `Test/GameInputTests/InputActionMapTests.cs`，覆盖单键/多键 OR、修饰键、1D/2D 组合轴归一化、按住键时运行期改键防误触发、窗口失焦释放、跨场景持久快照、JSON 序列化往返与损坏回退、`IGamepadInputProvider` 模拟注入以及 `ActionVerticalSlice3D` 改键往返验证。

## Non-goals

- 本切片不接入原生 XInput / Win32 RawInput / GLFW Joystick 物理手柄轮询与热插拔（留待后续 `INPUT-01b` 在有物理手柄时实测）；
- 不做编辑器图形化键位设置面板或音频/触屏多指手势；
- 不删除或破坏既有 `PlayerInputSnapshot` 与 `GameUpdateContext.Input` 公开构造函数及字段；
- 不修改任何 C++ 窗口/输入绑定接口（`Tools/CodeGen/interface-ids.lock` 与 `binding-methods.lock` 零变更）。

## Capabilities

### New Capabilities
- `input-action-map-and-rebinding`: 定义键鼠声明式 `InputAction` / `InputActionMap` 映射层、修饰键与 1D/2D 组合轴求值、运行期安全改键与 JSON 持久化，以及 `IGamepadInputProvider` 预留契约。

### Modified Capabilities
- `window-input-routing`: 在保持既有 `update.Input`（`PlayerInputSnapshot`）100% 兼容的前提下，扩展 `GameUpdateContext` 发布不可变 `update.Actions`（`InputActionSnapshot`），并规范运行期改键时的持有态释放与 `waitForRelease` 防误触发语义。

## Impact

- **受影响模块**：`Scripting/Managed/Input/`（新增）、`Scripting/Managed/{GameInput.cs,GameSession.cs}`、`Samples/ActionVerticalSlice3D/CAResources/Game/ActionPlayerController.cs`、`Test/GameInputTests/{InputActionMapTests.cs,Program.cs,ActionVerticalSliceTests.cs}`。
- **封装与并发**：纯托管 `Scripting.Managed` 代码，零第三方包依赖、零 `Scripting.Editor` 污染、零 C++ 绑定锁变更；与 `RENDER-03` 文件面完全正交，可在 Wave 1 并行实施。
