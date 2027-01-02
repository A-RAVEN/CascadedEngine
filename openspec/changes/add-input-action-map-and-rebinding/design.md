# Design: 键鼠声明式 `InputAction` 动作映射与运行期重绑定（INPUT-01a）

## 1. 设计原则与边界（D1）

- **纯托管、零 C++ 绑定锁变更**：复用既有 `IWindow::GetKeyTransitionCount(int source, int control)`（`source = 1` 键盘、`source = 2` 鼠标按键），不新增原生窗口或 XInput 绑定。
- **100% 向后兼容**：保留既有 `PlayerInputSnapshot`（所有构造函数与字段）和 `GameUpdateContext.Input`，`PhysicsSandbox3D`、`TwoPass2D` 与所有既有 `GameInputTests` 零改动全通过。
- **查询零 GC 与不可变快照**：每帧采样复用内部物理通道池与临时工作数组（零字典/列表分配），最终发布不可变 `InputActionSnapshot`（携带当帧小尺寸只读状态数组，与既有 `PlayerInputSnapshot` 记录语义一致），保证工作线程延后持有上一帧快照绝不被后续帧覆盖；按 `InputActionId` 查询为 O(1) 零 GC 读取。
- **预留硬件手柄扩展点**：抽象 `IGamepadInputProvider` 接口，未来 `INPUT-01b` 接入物理 XInput/Gamepad 时无需改动上层 `InputActionMap` 或玩法脚本。

## 2. 核心数据模型（`Scripting/Managed/Input/`）（D2）

1. **控制与键码定义（`InputControl.cs`）**：
   - `public enum InputDeviceKind { Keyboard = 1, Mouse = 2, Gamepad = 3 }`（`Keyboard=1` / `Mouse=2` 与原生 `cawindow::InputSource` 数值对齐）；
   - `public readonly record struct InputControl(InputDeviceKind Device, int Code)`（提供静态工厂 `InputControl.Key(int code)`、`InputControl.MouseButton(int button)`、`InputControl.GamepadButton(int code)`、`InputControl.GamepadAxis(int axis)`）；
   - `[Flags] public enum InputModifiers { None = 0, Shift = 1, Ctrl = 2, Alt = 4 }`；
   - `public static class InputKeys`（常用 GLFW 键码常量：`W..Z`, `D0..D9`, `Space=32`, `Escape=256`, `Enter=257`, `Tab=258`, `LeftShift=340`, `LeftControl=341`, `LeftAlt=342`, `RightShift=344`, `RightControl=345`, `RightAlt=346`, `Up/Down/Left/Right`, `F1..F12` 等）与 `public static class InputMouseButtons`（`Left=0`, `Right=1`, `Middle=2`）。
2. **绑定与动作定义（`InputActionMap.cs`）**：
   - `public enum InputActionKind { Button = 0, Axis1D = 1, Axis2D = 2 }`
   - `public enum InputBindingKind { Digital = 0, Composite1D = 1, Composite2D = 2, AnalogAxis = 3 }`
   - `public sealed record InputBinding`：
     - `Digital`：`Control` + 可选 `Modifiers`（`InputModifiers.None` 表示不要求修饰键；设 `Shift` 时左/右 Shift 任一按下即满足）；
     - `Composite1D`：`Negative` + `Positive` 两个 `InputControl`（同时按下抵消为 `0`）；
     - `Composite2D`：`Up` / `Down` / `Left` / `Right` 四个 `InputControl`（对角线长度 > 1 时单位化，输出标准 `Vector2`）；
     - `AnalogAxis`：`Control`（用于预留手柄模拟轴 + `Deadzone`）。
   - `public sealed class InputActionDefinition`：`Name`（非空唯一，大小写不敏感查重）、`Kind`、`List<InputBinding> Bindings`。
   - `public sealed class InputActionMap`：
     - 流式构造：`AddButton(name, params InputBinding[])`、`AddAxis1D(name, ...)`、`AddAxis2D(name, ...)`；
     - 运行期编辑：`TryRebind(string actionName, int bindingIndex, InputBinding newBinding, out string error)`、`ReplaceBindings(string actionName, IReadOnlyList<InputBinding> bindings)`、`ResetTo(InputActionMap defaults)`、`Clone()`；
     - 校验：`Validate(out string error)`（拒绝空名、重复动作名、空/非法 `Control.Code < 0`、类型与绑定不匹配如 `Axis2D` 仅挂 `Composite1D`）；
     - JSON 持久化（`schemaVersion = 1`）：`ToJson()`、`TryFromJson(string json, out InputActionMap map, out string error)`、`Save(string path)`（先写临时文件再 `File.Move(..., overwrite: true)` 原子替换，自动建父目录）、`LoadOrDefault(string path, Func<InputActionMap> defaultFactory, out bool usedFallback)`（文件不存在、JSON 损坏、版本不支持或校验失败时**安全回退默认映射且不抛异常**）。
3. **逐帧快照与零分配查询（`InputActionSnapshot.cs`）**：
   - `public readonly record struct InputActionId(int Index)`（`IsValid => Index >= 0`）；
   - `public readonly record struct InputActionState(ButtonState Button, float Axis1D, Vector2 Axis2D)`（`bool Active => Button.Held || Button.Pressed || MathF.Abs(Axis1D) > 1e-4f || Axis2D.LengthSquared() > 1e-8f`）；
   - `public sealed class InputActionSnapshot`：
     - 字段：`ulong Update`、`int Revision`（地图版本号，每次改键递增）；
     - 只读索引：`InputActionState Get(string actionName)`、`InputActionState Get(InputActionId id)`、`bool TryGetId(string actionName, out InputActionId id)`、`ButtonState GetButton(string name)`、`float GetAxis1D(string name)`、`Vector2 GetAxis2D(string name)`；
     - 不可变值数组快照：工作线程延后持有上一帧 `InputActionSnapshot` 安全无竞态、不访问原生窗口。
   - 在 `GameUpdateContext` 新增纯加法属性：`public InputActionSnapshot Actions { get; internal init; } = InputActionSnapshot.Empty;`。

## 3. 动态通道追踪与安全改键状态机（D3）

扩展 `Scripting/Managed/GameInput.cs` 与 `GameSession.cs`：
- **通道池**：`GameInput` 维护一张按 `(InputDeviceKind, int Code)` 索引的 `ButtonChannel` 表，覆盖当前 `InputActionMap` 引用的全部键鼠控制键及修饰键（`L/R Shift`、`L/R Ctrl`、`L/R Alt`）；
- **单帧求值**：
  1. 对通道池中每个控制键只调用一次 `readTransitions(source, code)`，得到本帧精确边沿 `(Pressed, Held, Released)`（多绑定共用同一物理键绝不重复消费边沿）；
  2. 对每个 `InputActionDefinition` 聚合其所有 `Bindings`：
     - 每个绑定独立维护各自的 `waitForRelease` 标志（解决「按住 W 移动期间将 Attack 改绑到 W」的共享物理键反例：W 的物理通道游标保持连续让 `Move` 持续 `Held`，同时新建立的 `Attack→W` 绑定单独等待 W 松开再重按才激活）；
     - `Button`：多绑定按逻辑 OR 聚合（与现有 `CombineSprint` 同构：按住第二绑定键时不重复触发上升沿，仅在失去**最后一个**有效持有来源时才触发 `Released`）；若绑定带 `Modifiers`，仅在对应修饰键 `Held` 时激活；
     - `Axis1D`：叠加所有 `Composite1D` / `AnalogAxis` 并钳位至 `[-1, 1]`；派生 `Button` 保留底层物理通道的短按边沿（两次更新间按下并释放的同帧短按仍报告 `Pressed=true, Released=true`）；
     - `Axis2D`：叠加所有 `Composite2D` 并在长度 > 1 时归一化；派生 `Button` 同样聚合底层四向物理通道的短按与持有边沿；
  3. 同步生成不可变 `InputActionSnapshot(update, revision, statesArray, nameToIndex)` 随 `GameUpdateContext.Actions` 发布。
- **运行期改键 / 换图防幽灵触发**：
  - 当调用 `SetActionMap(map)` 或 `Rebind(...)` 时：
    - 保留已持续跟踪且仍在新地图中的物理键游标（避免改了 Attack 键却打断正在按住的 W 移动）；
    - 对所有**新建或变更后的绑定**检查目标物理键当前是否处于按下态（`(cursor & 1) != 0` 或物理通道已 `Held`），若是则在该绑定上置 `waitForRelease = true`（无论该物理键是新加入通道还是已被其他动作共享，均屏蔽幽灵触发直到松开并重新按下）；
    - 对**被移除绑定**的动作，仅当该动作失去最后一个有效持有来源（没有其他剩余绑定仍被按住）时，才在下一帧快照中干净释放（`Held = false, Released = true`），绝不卡死在常按态；
  - 窗口失焦 / 目标切换时沿用既有 `RouteTo(null)` 逻辑，同时清空全部动作 `Held` 状态并同步补发 `Released`。
- **手柄扩展钩子（`IGamepadInputProvider`）**：
  - `public interface IGamepadInputProvider { bool Connected { get; } ButtonState SampleButton(int code); float SampleAxis(int axisCode); }`；
  - `GameInput` 支持注入可选 `IGamepadInputProvider`（生产默认 `null`，`InputActionMapTests` 可用纯内存测试桩完整验证模拟轴死区与断连回零）。
- **托管公开入口（`GameInputSystem`）**：
  - 暴露线程安全、会话绑定的 `GameInputSystem.SetActionMap(InputActionMap)`、`CurrentActionMap`、`TryRebind(...)`、`SaveActionMap(path)` 与 `ResetToDefault()`（会话结束自动清理，避免跨试玩会话残留）。

## 4. `ActionVerticalSlice3D` 迁移与验证计划（D4）

- 在 `Samples/ActionVerticalSlice3D/CAResources/Game/` 新增 `ActionSliceInputMap.cs` 定义默认键鼠映射：`Move`（2D WASD）、`Jump`（Space）、`Sprint`（LeftShift | RightShift）、`Attack`（J | MouseLeft）、`Dodge`（K | MouseRight）、`Pause`（Escape）；
- `ActionPlayerController.cs` 与 `ActionSliceProject.cs` 启动时通过 `InputActionMap.LoadOrDefault(overridePath, ActionSliceInputMap.CreateDefault, ...)` 注册到 `GameInputSystem`（覆盖文件路径仅在设置环境变量 `CASCADED_ACTION_SLICE_INPUT_CONFIG` 或用户本地可写目录时生效，默认零写盘、不污染仓库与只读导出包），并统一从 `update.Actions` 读取全部玩法动作（含 `ActionSliceProject.cs` 的 `Pause` 切换）；
- 将纯 CPU 的 `ActionSliceInputMap.cs` 按现有 `ActionSliceAnimGraph.cs` 方式以 `Compile Include` 链接进 `Test/GameInputTests/GameInputTests.csproj`；
- **验收**：
  - `Test/GameInputTests/InputActionMapTests.cs`：全覆盖单键/多键 OR、修饰键、1D/2D 组合归一化与同帧短按保留、新物理键及**共享已按住物理键（如按住 `W` 时将 `Attack` 从 `J` 改绑到 `W`）**的绑定级 `waitForRelease`、多绑定仅移除其一时不误发 `Released`、旧键释放不卡死、失焦释放、工作线程延后读旧快照不被覆写、JSON 原子保存/损坏回退、`IGamepadInputProvider` 模拟注入；
  - `Test/GameInputTests/ActionVerticalSliceTests.cs`：新增 `ActionSliceInputMap` 默认映射与运行期改键（如将 `Attack` 从 `J` 改绑到 `U`）驱动 `ActionPlayerController` 往返单测；
  - 全量既有门禁（`check_action_vertical_slice.py`、`check_standalone_player.py`、`check_editor_launcher.py`）零回归全绿。
