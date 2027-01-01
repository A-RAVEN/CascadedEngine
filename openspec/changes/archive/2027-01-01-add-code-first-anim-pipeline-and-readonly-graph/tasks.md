# Tasks: add-code-first-anim-pipeline-and-readonly-graph (`ANIM-03`)

## 1. Code-First State Machine & Unreal-Style Pose Pipeline Primitives (`Packages/Animation`)

- [x] 1.1 [US1] 在 `Packages/Animation/` 实现强类型声明式 `AnimStateMachine<TState>`（流式 `State`/`Transition`/`AnyTransition`/`ExitTransition`、`[CallerArgumentExpression]` 自动捕获条件源码、优先级防自打断、单帧/短缓冲自动清零 `AnimTrigger` 与 `ValidateTopology()` 不可达/死胡同静态体检）。
- [x] 1.2 [US2] 实现 `PoseBuffer`、`BlendSpace1D`（支持 `SyncMarker` 步态相位同步与主权重事件过滤 `DominantOnly`）、`AvatarMask`（绑定 `Skeleton` 展平拓扑权重表）及 `PoseOps.BlendPerBone`（`Override`）与 `PoseOps.ApplyAdditive`（`Additive` 差值叠加）。
- [x] 1.3 [US2] 实现 `AnimMontage`（`[AssetType("cascaded.animation.montage", Version = 1, Extension = ".montage")]` `.montage` 含 `AssetRef<AnimationClip>` 双写裁剪支持 + 代码构造）、`MontageSlot`（`Play`/`JumpToSection`/`Stop`/自动 `BlendOut`）、`AnimNotifyState`（`Begin`/`Tick`/`End` 及打断/跳转/停止必发 `End` 契约）与 `Inertializer`（五次多项式惯性化衰减、高频连招打断 O(1) 内存、零嵌套混合栈、姿态求值热路径稳态 0 B GC 分配）。
- [x] 1.4 [US3] 在 `SkeletonPoseEvaluator` 拆分单趟 `EvaluateComponentSpace` 与 `ComputeSkinMatricesFromComponentSpace`，并实现 `TwoBoneIK.Solve`（解析余弦定理 + 极向量 + 共线/超长钳位）与 `LookAtSolver.Solve`（最大偏角钳位）。

## 2. Read-Only Live Topology Telemetry, CLI Introspection & Editor Monitor

- [x] 2.1 [US4] 在 `Scripting/Managed/AnimDebugRegistry.cs` 定义零耦合纯数据 `AnimDebugSnapshot` 契约与按需拉取提供者注册表（实例自身轻量保存最近转换，查询时按需构建快照，关闭监视器时 0 持续分配），接入 `Packages/Animation` 上报节点/边/条件文案/体检告警/活跃状态/进度/转换轨迹/Montage/Inertializer；通过 `EngineCommands.Register` 注册只读命令 `anim.inspect`（`format=json` 返回快照对象，`format=mermaid` 通过 `EngineCommandResult.SuccessObject(mermaidText)` 返回兼容 `CommandPipeServer` 的 JSON 字符串）。
- [x] 2.2 [US4] 在 `Scripting/Managed/Editor/` 与 `EditorWeb/` 实现只读「动画监视器」：在 `EditorProtocol.cs` 注册非对象作用域命令白名单 `anim-inspect`，在 `EditorService.cs` 接入主线程分发；在 `EditorWeb/vite.config.ts` 登记 `anim-graph.html` 构建入口并实现 `EditorWeb/src/anim-graph.ts` 轻量只读 SVG 自动分层拓扑图（缩放平移与活跃节点/边高亮，零编辑落盘与零撤销栈）；在 `ImGuiEditorShell.cs` 提供实时状态/进度/权重/Montage/转换日志面板与拓扑页访问入口。

## 3. Verification, Dual-Config Builds & Gates

- [x] 3.1 [US1-4] 在 `Test/GameInputTests/` 新增 `AnimPipelineTests.cs` 并接入 `Program.Main()`：覆盖声明式 FSM 优先级/自动条件文案/拓扑体检、`BlendSpace1D` SyncMarker 相位对齐与防双倍事件、`AvatarMask` Override/Additive、`AnimMontage` Section 跳转与 `AnimNotifyState` 打断必 `End`、`Inertializer` 高频连招打断 0 B 分配与单位四元数不变量、`TwoBoneIK`/`LookAt` 解析真值及 `anim.inspect` JSON/Mermaid 输出。
- [x] 3.2 [US1-4] 升级 `Tools/check_skeletal_animation.py`（或新增端到端用例）验证 `Inertializer` + `TwoBoneIK` + `MontageSlot` 在双后端（Vulkan & D3D12）实时 GPU 蒙皮渲染正确且 `PKG-03` 2D 导出零 `Cascaded.Animation.dll` 泄漏；完成双配置构建（验证 `CA_BIND()` 锁定文件 0 变更）、双配置 `check_interface_encapsulation.py`、全套静默 + 后台 `--interactive` + 显式 `--input-mode foreground` 门禁与双独立复审后归档。
