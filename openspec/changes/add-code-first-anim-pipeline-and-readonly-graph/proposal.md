# Proposal: Code-First Unreal-Style Animation Pipeline & Read-Only Live Graph (`ANIM-03`)

## Why

- `ANIM-02` 已落地纯托管可选包 `Packages/Animation` 的单剪辑采样、两剪辑 `Crossfade`、拓扑序 `ParallelFor` FK 与双后端 GPU 蒙皮，但角色动画走向真实玩法仍缺少更高层的姿态组合与动作打断体系：状态切换只能手写裸分支，技能/受击容易引发状态爆炸，过渡中途再打断会出现混合栈嵌套，缺少带打断收尾保证的区间通知（`AnimNotifyState`）与 Component-Space IK 后处理。
- 面向 AI 协作与工程师高频迭代场景，传统“可编辑可视化节点连线编辑器”开发与维护成本极高（框选/拖拽/坐标落盘/撤销/双向合并冲突）且对 AI 与 Git diff 极不友好；相反，吸收虚幻引擎最成熟的 **「Pose Pipeline（姿态管道）+ Montage/Slot + Inertialization + NotifyState + Component-Space IK」** 范式，以 **强类型声明式 C# 代码为唯一真相源（Code-First）**，再配合 **零编辑复杂度的只读自动拓扑监视器**，既能释放 AI 与秒级 C# 热重载的全部效率，又能让人眼在 2 秒内看清状态机全局结构与实时运行态。

## What Changes

1. **强类型声明式 C# 状态机 Builder（`Packages/Animation/AnimStateMachine.cs`）**：
   - 提供 `AnimStateMachine<TState>`（支持任意 `enum` 状态键）与流式声明 API（`.State(...)`、`.Transition(...)`、`.AnyTransition(...)`、`.ExitTransition(...)`）；
   - 利用 C# 10 `[CallerArgumentExpression(nameof(condition))]` 自动捕获转换条件源码文案（零手写重复标注），支持显式优先级、`canTransitionToSelf = false` 防鬼畜自打断、单帧/短缓冲自动清零的 `AnimTrigger` 与静态结构体检 `ValidateTopology()`（检测不可达状态与无出口死胡同）；
   - 运行时热路径零字符串查找、零装箱、零 GC 分配，可与 `ScriptTaskScope.ParallelFor` 多角色并行求值无缝配合。
2. **虚幻级纯 C# 姿态管道原语（`Packages/Animation/`，0 C++ 绑定锁变更）**：
   - **`PoseBuffer` 与 `BlendSpace1D`**：预分配 `JointLocalPose[]` 工作缓冲；支持按标量参数平滑混合多段剪辑，内置 **Sync Markers（步态相位同步标记）** 对齐不同周期的 `Walk`/`Run` 左右脚相位，并支持主权重事件过滤防止过渡期间双倍脚步声。
   - **`AvatarMask` 与分层混合**：`AvatarMask` 首次绑定 `Skeleton` 时按拓扑序展平为 `float[jointCount]` 权重表（O(1) 数组访问）；提供 `PoseOps.BlendPerBone`（`Override` 局部覆盖，如上半身挥剑）与 `PoseOps.ApplyAdditive`（相对参考姿态的差值叠加，如呼吸/受击抖动/瞄准偏移）。
   - **`AnimMontage` 与 `MontageSlot`**：独立 `[AssetType]` 资产（`[AssetType("cascaded.animation.montage", Version = 1, Extension = ".montage")]`，支持 `AssetRef<AnimationClip>` 双写引用与 `PKG-02 --prune-assets` 裁剪）与纯代码构造双轨；支持分段 `Sections`、连招跳转 `JumpToSection`、自定义 `BlendIn`/`BlendOut` 时长与自动回退底座状态机，彻底把攻击/翻滚/受击/交互请出状态机。
   - **`Inertializer`（惯性化过渡）**：在姿态管道下游提供全局惯性化节点，状态机切换或 Montage 打断只需发一次 `Request(duration)`，下游记录切变瞬间位置/旋转及速度差并以五次多项式（Quintic Hermite）平滑衰减归零——高频连续打断永远只采样 **1 条活跃分支**、内存 O(1) 封顶、零混合嵌套。
   - **`AnimNotifyState`（区间状态通知）**：在 `AnimationClip` / `AnimMontage` 支持带 `[StartTime, EndTime]` 的区间通知（`Begin` / `Tick` / `End`），运行时严格保证即使动画被中途打断、跳转或停止也必定按确定性顺序补调 `End()`（杜绝攻击判定框或无敌帧泄漏）。
3. **Component-Space IK 后处理（`Packages/Animation/AnimationIkSolvers.cs`）**：
   - 在 `SkeletonPoseEvaluator` 拆分单趟 `EvaluateComponentSpace` 与 `ComputeSkinMatricesFromComponentSpace`（零重复 FK）；
   - 提供解析解 **`TwoBoneIK.Solve`**（支持极向量 Pole Vector 与最大伸展夹角保护，便于与 `Packages/Jolt` 射线联动做脚部贴斜坡）与 **`LookAtSolver.Solve`**（带偏航/俯仰角度钳位）。
4. **只读实时动画拓扑图与遥测监视器（零可视化编辑复杂度）**：
   - 在 `Scripting.Managed` 定义零依赖 `Packages/Animation` 的纯数据只读遥测契约 `AnimDebugSnapshot`（复用 `PKG-03` 隔离红线，节点/边/自动捕获条件文案/体检告警/活跃状态与归一化进度/最近转换轨迹/Montage 槽/层权重/Inertialization 剩余衰减）；
   - 通过 `CLI-01` `CommandBus` 注册只读命令 `anim.inspect`（支持 `json` 与 `mermaid` `stateDiagram-v2` 输出，供人类文档与 AI 排错直连）；
   - 在编辑器内提供轻量的只读「动画监视器」视图（ImGui 实时权重/进度/Montage/事件面板 + `EditorWeb` 轻量只读 SVG 自动分层拓扑图，支持缩放平移与活跃节点/边实时高亮——**严格只读，零拖拽编辑、零坐标落盘、零撤销栈**）。

## Non-goals

- **不做**可视化节点拖拽连线编辑器、坐标持久化、双向代码生成或蓝图虚拟机（C# 代码为唯一真相源）。
- **不做** Root Motion 物理位移接管或 UE5 Motion Matching 动捕特征数据库检索（`Pose Pipeline + Inertialization` 已为其预留干净插槽）。
- **不改** C++ 绑定/方法锁（`Tools/CodeGen/interface-ids.lock`、`binding-methods.lock` 保持 **0 变更**），不向纯 2D/无动画工程引入 `Cascaded.Animation.dll` 依赖。

## Capabilities

### New Capabilities
- `code-first-anim-pipeline-and-readonly-graph`: 定义纯托管可选包 `Packages/Animation` 的声明式 C# 状态机 Builder、虚幻式姿态管道原语（`BlendSpace1D`+Sync Markers、`AvatarMask` 分层/Additive、`AnimMontage`/`MontageSlot`、`Inertializer`、`AnimNotifyState` 必 `End` 契约、Component-Space `TwoBoneIK`/`LookAt`）以及只读动画拓扑遥测（`anim.inspect` JSON/Mermaid + 编辑器只读监视器）。

### Modified Capabilities
- （无既有主规范破坏性变更：`ANIM-01`、`ANIM-02`、`CLI-01`、`PKG-02`/`PKG-03` 既有契约保持 100% 向后兼容。）

## Impact

- **Affected Components**: `Packages/Animation/`（新增 `AnimStateMachine.cs`、`BlendSpace1D.cs`、`AvatarMask.cs`、`AnimMontage.cs`、`Inertializer.cs`、`AnimNotifyState.cs`、`AnimationIkSolvers.cs`、`AnimDebugTelemetry.cs`，扩展 `SkeletonPoseEvaluator.cs`）、`Scripting/Managed/`（零耦合纯数据只读遥测桥接 `AnimDebugRegistry.cs`）、`Scripting/Managed/Editor/`（`EditorProtocol.cs` `anim-inspect` 白名单 + `EditorService.cs` 主线程分发 + `ImGuiEditorShell.cs` 轻量动画监视器与拓扑页入口）、`EditorWeb/`（`vite.config.ts` 新增 `anim-graph.html` 入口 + `src/anim-graph.ts` 轻量只读 SVG 拓扑视图）、`Test/GameInputTests/`（`AnimPipelineTests.cs`）、`Tools/check_skeletal_animation.py`（可选扩展或独立回归脚本）。
- **Binding & ABI Impact**: **0 changes** to `Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock`。
- **Risk**: 中——需严控 `Inertializer` 四元数角速度差分/半球对齐与 `TwoBoneIK` 奇异共线保护，通过解析真值与对抗性高频连续打断单测锁死。
