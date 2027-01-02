# Tasks: 键鼠声明式 `InputAction` 动作映射与运行期重绑定（INPUT-01a）

## 1. 声明式输入契约与持久化（`Scripting/Managed/Input/`）
- [x] 1.1 新增 `Scripting/Managed/Input/InputControl.cs`（`InputDeviceKind`、`InputControl`、`InputModifiers`、`InputKeys`、`InputMouseButtons`）与 `IGamepadInputProvider.cs`（预留硬件手柄抽象接口）。
- [x] 1.2 新增 `Scripting/Managed/Input/InputActionMap.cs`（`InputActionKind`、`InputBindingKind`、`InputBinding`、`InputActionDefinition`、`InputActionMap`、`Validate`、`TryRebind`、`ReplaceBindings`、`ResetTo`、schema v1 JSON 序列化、原子 `Save` 与损坏安全回退 `LoadOrDefault`）。
- [x] 1.3 新增 `Scripting/Managed/Input/InputActionSnapshot.cs`（`InputActionId`、`InputActionState`、不可变逐帧 `InputActionSnapshot`），并在 `GameUpdateContext` 纯加法新增 `Actions` 属性（100% 保留既有 `Input` / `PlayerInputSnapshot` 兼容）。

## 2. 动态通道追踪、安全改键与会话集成（`Scripting.Managed`）
- [x] 2.1 扩展 `Scripting/Managed/GameInput.cs`：按活动 `InputActionMap` 动态跟踪所涉全部键盘/鼠标控制键与修饰键，单帧每物理键仅采样一次并聚合多绑定 OR / 修饰键 / `Composite1D` / `Composite2D`（对角归一化并保留物理通道短按边沿）/ 可选 `IGamepadInputProvider`；运行期改键保留未变键物理游标、在新建/变更绑定上独立维护 `waitForRelease`（覆盖共享已按住键如 `J→W`）、动作仅在失去最后有效按住绑定时补发 `Released`，并发布不可变当帧 `InputActionSnapshot`。
- [x] 2.2 在 `Scripting/Managed/GameSession.cs` 暴露 `GameInputSystem` 受控托管 API（设置/查询/重绑定/保存动作映射，会话结束自动清理不残留），并同步接入窗口失焦/切换目标时的 `Actions` 持有态释放。

## 3. `ActionVerticalSlice3D` 样板迁移
- [x] 3.1 新增 `Samples/ActionVerticalSlice3D/CAResources/Game/ActionSliceInputMap.cs` 定义默认键鼠映射（`Move` WASD、`Jump` Space、`Sprint` L/R Shift、`Attack` J/MouseLeft、`Dodge` K/MouseRight、`Pause` Escape）。
- [x] 3.2 更新 `Samples/ActionVerticalSlice3D/CAResources/Game/ActionPlayerController.cs` 与 `ActionSliceProject.cs`（含暂停键）通过 `GameInputSystem` 注册并从 `update.Actions` 读取全部动作（支持环境变量指定外部覆盖配置文件，默认零写盘不污染仓库/只读资产），并在 `Test/GameInputTests/GameInputTests.csproj` 以 `Compile Include` 链接纯 CPU 的 `ActionSliceInputMap.cs`。

## 4. 单元测试与全量回归验收
- [x] 4.1 新增 `Test/GameInputTests/InputActionMapTests.cs` 并接入 `Program.cs`：覆盖单键/多键 OR、修饰键、1D/2D 组合归一化与同帧短按保留、独立新键与共享已按住物理键（`J → 已按住 W`）改键绑定级 `waitForRelease`、多绑定移除单键不误发 `Released`、旧键释放不卡死、失焦释放、工作线程延后读旧快照不被覆写、JSON 原子写盘与损坏回退、`IGamepadInputProvider` 模拟注入（死区+断连回零）。
- [x] 4.2 在 `Test/GameInputTests/ActionVerticalSliceTests.cs` 新增 `ActionSliceInputMap` 默认映射与运行期改键（`J → U` 及 `Escape → P`）往返校验。
- [x] 4.3 运行双配置 `build.py`、`check_interface_encapsulation.py`、`GameInputTests`（Release/Debug）、`check_action_vertical_slice.py`、`check_standalone_player.py` 及编辑器双门禁（`check_editor_launcher.py` 静默 + 真前台桌面 `--interactive --input-mode foreground`，若锁屏按 `AGENTS.md` 标 `PENDING_INTERACTIVE_DESKTOP_VERIFY`），确认零回归且 `interface-ids.lock`/`binding-methods.lock` 零变更，将完整结果写入 `evidence/verification.md`。
