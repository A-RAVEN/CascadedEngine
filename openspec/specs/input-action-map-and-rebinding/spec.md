# input-action-map-and-rebinding Specification

## Purpose
定义纯托管声明式键鼠输入动作映射（`InputAction` / `InputActionMap` / `InputActionSnapshot`）、schema v1 JSON 原子持久化与损坏回退、运行期安全重绑定（绑定级 `waitForRelease`、共享物理键不断流、旧键干净释放）与预留硬件手柄扩展接口 `IGamepadInputProvider`（INPUT-01a）。

## Requirements

### Requirement: 键鼠声明式 `InputAction` / `InputActionMap` 映射与 JSON 持久化
`Scripting.Managed` MUST 在零 C++ 绑定锁变更与保持既有 `PlayerInputSnapshot` 100% 兼容的前提下，提供声明式键鼠动作映射与持久化能力：
- 支持 `InputDeviceKind`（`Keyboard`/`Mouse`/预留 `Gamepad`）、`InputControl`、`InputModifiers`（`Shift`/`Ctrl`/`Alt`）以及三类 `InputActionKind`（`Button`、`Axis1D`、`Axis2D`）；
- 支持单键/鼠标按键绑定（含可选修饰键）、多绑定逻辑 OR 聚合、`Composite1D`（正负抵消）与 `Composite2D`（四向组合并对角线归一化至单位长度）；
- `InputActionMap` MUST 支持 schema v1 JSON 序列化、原子写盘 `Save(path)`、`LoadOrDefault(path, defaultFactory)`（文件缺失、JSON 损坏、版本不支持或校验不通过时安全回退默认映射且不抛异常）与合法性校验 `Validate`；
- 预留 `IGamepadInputProvider` 抽象接口（连接态、按键边沿与模拟轴死区采样），无硬编码原生手柄依赖且支持纯内存测试桩注入。

#### Scenario: 组合键、2D 轴归一化、JSON 原子保存与损坏文件安全回退
- **WHEN** 构造包含 `Move`（WASD 2D 组合轴）、`Attack`（`J` 或鼠标左键多绑定）、`PowerAttack`（`Shift+J` 修饰键）的 `InputActionMap`，执行原子保存后重载，并额外对截断/非法版本 JSON 调用 `LoadOrDefault`
- **THEN** 同时按下 `W+D` 时 `Move.Axis2D` MUST 归一化为单位斜向向量（长度约 `1.0`）；按下 `J` 或鼠标左键均可触发 `Attack` 且按住其一时再按另一个不重复触发上升沿；未按 Shift 时单独按 `J` 不触发 `PowerAttack`；合法 JSON 往返完全等价，损坏 JSON 静默回退至默认映射且不抛出异常

### Requirement: 运行期安全重绑定与零误触发焦点/持有态治理
`GameInput` 与 `GameInputSystem` MUST 支持在游戏会话运行期动态更换或重绑定 `InputActionMap` 且保证输入边沿语义严格正确：
- 重绑定单个动作时，未改动动作（如正在按住的移动键）MUST 保持持续 `Held` 不断流；
- 若新绑定的物理键在改键瞬间正处于按下态（无论该物理键是新加入通道还是已被其他动作共享，如按住 `W` 移动期间将 `Attack` 改绑至 `W`），系统 MUST 在该新绑定上置 `waitForRelease` 屏蔽幽灵 `Pressed`，直到该键松开并重新按下才激活，同时不得打断共享该键的原有动作持续 `Held`；
- 若被移除绑定的动作失去最后一个有效持有来源，下一帧快照 MUST 干净补发 `Released` 且 `Held == false`，绝不卡死在常按态；若该动作仍有另一有效绑定处于按住态，则保持 `Held` 且不误发 `Released`；
- `Samples/ActionVerticalSlice3D`（含 `ActionPlayerController.cs` 与 `ActionSliceProject.cs` 的暂停逻辑）MUST 通过声明式 `ActionSliceInputMap` 与 `update.Actions` 驱动全部玩法动作，支持外部路径覆盖配置且不污染仓库或只读 `CAAssets/`。

#### Scenario: 按住共享物理键或独立新键运行期改键不产生幽灵触发且未改动作持续保持
- **WHEN** 玩家正按住 `W` 移动且同时按住 `U` 键，运行期先将 `Attack` 从 `J` 重绑定为 `U`，随后再将 `Attack` 重绑定为已被 `Move` 共享按住的 `W`
- **THEN** 两次改键后的下一帧 `Move` MUST 保持持续 `Held` 不中断；`Attack` MUST 均保持 `Pressed == false, Held == false`（绝不幽灵出刀）；直到松开目标键并重新按下才触发一次 `Attack.Button.Pressed == true`；若改键前 `Attack` 正按住 `J` 且无其他有效按住绑定，改键后 MUST 补发 `Released`
