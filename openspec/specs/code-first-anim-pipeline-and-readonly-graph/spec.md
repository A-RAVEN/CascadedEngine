# code-first-anim-pipeline-and-readonly-graph Specification

## Purpose
定义纯托管可选包 `Packages/Animation` 的声明式 C# 状态机 Builder、虚幻式姿态管道原语（`BlendSpace1D`+Sync Markers、`AvatarMask` 分层/Additive、`AnimMontage`/`MontageSlot`、`Inertializer`、`AnimNotifyState` 必 `End` 契约、Component-Space `TwoBoneIK`/`LookAt`）以及只读动画拓扑遥测（`anim.inspect` JSON/Mermaid + 编辑器只读监视器）（ANIM-03）。

## Requirements

### Requirement: 强类型声明式状态机与自动条件文案捕获

`Packages/Animation` MUST 提供强类型、零 GC 热路径的声明式状态机 `AnimStateMachine<TState>`：
- 支持以 `enum` 定义状态，经流式 Builder 声明 `State`、`Transition`、`AnyTransition`（默认 `canTransitionToSelf = false`）与 `ExitTransition`；
- 转换条件 MUST 利用 `[CallerArgumentExpression]` 自动记录可读条件表达式文本，支持显式优先级与每帧至多一次主转换防振荡；
- 提供 `ValidateTopology()` 静态检测不可达状态与非终态无出口死胡同；提供单帧/短缓冲自动清零的 `AnimTrigger` 防延迟误触发。

#### Scenario: 声明式状态机优先级切换、自动条件捕获与拓扑体检
- **WHEN** 构造含 `Idle`/`Move`/`Jump`/`Fall` 及一个孤立 `Unused` 状态的 `AnimStateMachine<Locomotion>`，配置高优先级 `AnyTransition(Jump)` 与低优先级 `Transition(Idle -> Move)`
- **THEN** `ValidateTopology()` MUST 报告 `Unused` 为不可达状态；当 `speed > 0.1f` 与 `jumpTrigger` 同帧为真时 MUST 命中更高优先级的 `Jump`；导出拓扑边的条件标签 MUST 自动包含源表达式文本而非空串；未被消费的 `AnimTrigger` 在过期后 MUST 自动清零

### Requirement: 虚幻式姿态管道原语、Montage/Slot、Inertialization 与 NotifyState

`Packages/Animation` MUST 提供可独立组合的纯 C# 零 GC 姿态原语：
- `BlendSpace1D` MUST 支持按标量权重平滑混合相邻剪辑、基于 `SyncMarker` 对齐不同周期剪辑的步态相位（含重复同名标记按区间序数对齐与单调事件展开），并支持主权重事件过滤防止过渡期间重复触发同类事件；
- `AvatarMask` MUST 绑定到 `Skeleton` 拓扑序展平为 O(1) 权重数组，支持 `PoseOps.BlendPerBone`（`Override`）与 `PoseOps.ApplyAdditive`（相对参考姿态差值叠加）；
- `AnimMontage`（支持 `[AssetType("cascaded.animation.montage", Version = 1, Extension = ".montage")]` `.montage` 与 `AssetRef<AnimationClip>` 双写裁剪，亦支持代码构造）与 `MontageSlot` MUST 支持分段 `Section` 跳转、`RateScale`/段级剪辑覆盖、连续同剪辑跨段通知连续性、连招打断与播毕自动 `BlendOut` 归还底座姿态；
- `Inertializer` MUST 在任意高频状态/Montage 打断时仅求值单一目标分支，以固定 `O(JointCount)` 内存通过五次多项式平滑衰减位姿差（严格无过冲 `-2.5*x/v` 钳位，所有输出旋转保持有限且单位长度）；
- `AnimNotifyState` MUST 在进入/驻留/离开 `[StartTime, EndTime]` 时派发 `Begin`/`Tick`/`End`，且在动画被中途打断、跳转或停止时 MUST 保证补发 `End`。

#### Scenario: 连续高频打断、Montage 连招与 NotifyState 必 End 收尾
- **WHEN** 角色在 `BlendSpace1D` 行走中播放带 `[0.1s, 0.4s]` `HitboxActive` `AnimNotifyState` 的攻击 `AnimMontage`，在第 `0.2s` 触发 `HitboxActive.Begin` 后立刻被受击 `AnimMontage` 打断并触发 `Inertializer.Request(0.18f)`
- **THEN** 运行时 MUST 立刻为旧攻击补发 `HitboxActive.End`（`activeHitboxes == 0`），`Inertializer` MUST 在 `0.18s` 内将姿态连续平滑过渡至受击姿态且无 NaN/非单位四元数，姿态求值稳态单帧推进与惯性衰减热路径 GC 分配 MUST 为 `0 B`

### Requirement: Component-Space IK 后处理

`SkeletonPoseEvaluator` MUST 支持单趟 FK 进入模型空间（`EvaluateComponentSpace`）并在执行 Component-Space IK 后生成蒙皮矩阵（`ComputeSkinMatricesFromComponentSpace`），零冗余 FK 重复计算：
- `TwoBoneIK.Solve` MUST 以解析余弦定理与极向量求解两段骨骼链并级联更新子骨骼，对超长/共线奇异目标安全钳位无 NaN；
- `LookAtSolver.Solve` MUST 按最大角度钳位转向目标并保持其余骨骼完好。

#### Scenario: TwoBoneIK 精确抵达可达目标与超长目标安全钳位
- **WHEN** 对总长 `2.0` 的两节骨骼链分别求解可达目标 `(0, 1.2, 0.8)` 与不可达超长目标 `(0, 10.0, 0)`
- **THEN** 可达目标末端关节模型空间位置误差 MUST `< 1e-3` 且两段骨长保持不变；不可达目标 MUST 沿目标方向安全伸直且无 NaN/Inf

### Requirement: 零编辑复杂度的只读实时拓扑监视器与 CLI 自省

引擎 MUST 在保持 `PKG-03` 依赖隔离的前提下（`Scripting.Managed` 仅定义纯数据快照契约，`Scripting.Editor` 不静态引用 `Cascaded.Animation.dll`）提供只读动画拓扑自省与实时监视：
- `CLI-01` `CommandBus` MUST 通过 `EngineCommands.Register` 注册只读命令 `anim.inspect`，支持输出完整拓扑+实时态 JSON 及通过 `EngineCommandResult.SuccessObject(mermaidText)` 返回的合法 Mermaid `stateDiagram-v2` 文本（多实体复合态按实体唯一前缀防全局状态 ID 碰撞）；动画实例自身轻量记录最近转换信息，查询时按需构建快照，关闭监视器时零持续快照分配；注销时校验提供者引用防止旧实例延迟销毁误删同名新实例；
- 编辑器 MUST 提供只读「动画监视器」（ImGui 面板 + 登记入 Vite 构建、`build.py` 产物检查与 `EditorProtocol`/`EditorService` 白名单的只读自动分层拓扑图 `anim-graph.html`）呈现活跃状态、进度、转换轨迹、Montage/层权重、Inertializer 衰减与实时活跃边高亮（严格只读、零节点编辑落盘）；
- 编辑器展示 `anim-graph.html` MUST 通过内置 `ICefPanel` 停靠面板模式切换（`CefPanelHost`）完成内嵌渲染，MUST NOT 通过 `Process.Start(UseShellExecute = true)` 启动系统外部浏览器；`EditorService` 在 `anim-graph.html` 缺失时 MUST 返回显式 `503` 中文诊断页。

#### Scenario: CLI 导出 Mermaid 与编辑器内嵌只读拓扑视图实时反映运行态
- **WHEN** 监视器未开启状态下，角色先执行状态转换并播放 Montage，随后首次调用 `anim.inspect`（`format=json` 与 `format=mermaid`）并在编辑器内通过内置面板打开 `anim-graph.html`
- **THEN** JSON 快照 MUST 按需即时构建并准确包含全部声明状态、自动捕获的条件表达式、当前活跃状态/进度、最近转换边与 Montage 权重；Mermaid 返回值 MUST 为合法 JSON 字符串且解码内容为合法 `stateDiagram-v2` 包含全部声明边且多实体无全局 ID 冲突；编辑器 MUST 在内置 CEF 面板中直接呈现只读拓扑图且不弹出外部浏览器；未查询且未开监视器时零快照构建开销
