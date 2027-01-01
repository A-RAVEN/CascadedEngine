# Design: Code-First Unreal-Style Animation Pipeline & Read-Only Live Graph (`ANIM-03`)

## Context

- `ANIM-02` 已验证 `Packages/Animation` 作为纯托管可选包在 Vulkan/D3D12 双后端、`ScriptTaskScope.ParallelFor` 多核求值与 `PKG-03` 裁剪隔离下的可行性。
- 本 change 在同一 `Packages/Animation` 包内补齐面向真实动作/3D 玩法的高层姿态管道，并严格遵守两条红线：① **零 C++ `CA_BIND()` 绑定锁改动**；② **`Scripting.Managed` / `Scripting.Editor` 不得静态引用 `Cascaded.Animation.dll`**（保持 `PKG-03` 2D/静态 3D 工程零载荷）。

## Goals / Non-Goals

- **Goals**:
  - 用声明式 C# Builder + 虚幻式姿态管道彻底消除状态爆炸与连线地狱；
  - 姿态求值热路径（状态转换 + `BlendSpace1D` + `MontageSlot` + `AvatarMask` + `Inertializer` + `TwoBoneIK` + `AnimNotifyState`）稳态保持 **0 B GC 分配**（按姿态求值单角色热路径统计，不含外层 `ScriptTaskScope.ParallelFor` 自身调度分配）且对多线程并行求值线程安全；
  - 以极低成本提供 **只读实时拓扑图 + CLI `anim.inspect`（JSON / Mermaid）**，让人类开发者与 AI 都能秒级洞察动画状态机结构与当前运行态。
- **Non-Goals**:
  - 不做任何可编辑节点画布或图形化脚本语言；
  - 不修改 `CAAN` v1 既有二进制头（`AnimNotifyState` 与 `SyncMarkers` 支持纯代码附加或可选 `.montage`/附加元数据，保持既有 `CAAN` v1 文件 100% 兼容）。

## Architecture Decisions

### D1: 强类型声明式 `AnimStateMachine<TState>` 与自动条件文案捕获
- `AnimStateMachine<TState> where TState : struct, Enum` 采用不可变拓扑定义（`AnimStateMachineDefinition<TState>`）+ 每角色可变运行时实例（`AnimStateMachineInstance<TState>`）分离设计：
  - `Transition(TState from, TState to, Func<bool> condition, float blendSeconds = 0.15f, int priority = 0, [CallerArgumentExpression(nameof(condition))] string conditionExpr = "")`；
  - `AnyTransition(TState to, Func<bool> condition, float blendSeconds = 0.1f, int priority = 10, bool canTransitionToSelf = false, [CallerArgumentExpression(nameof(condition))] string conditionExpr = "")`；
  - `ExitTransition(TState from, TState to, float exitNormalizedTime = 0.9f, float blendSeconds = 0.15f, Func<bool> extraCondition = null, ...)`。
- 转换求值规则：按 `priority` 降序先检 `AnyTransition`（排除 `to == current && !canTransitionToSelf`），再检当前状态的 `Transition` / `ExitTransition`；每帧至多执行 1 次主转换，避免无限循环振荡。
- 静态体检 `ValidateTopology()`：从初始状态做 BFS，报告 `UnreachableStates`（不可达节点）与 `DeadEndStates`（非终态且无出边节点，排除标记为 `terminal: true` 的死亡态）。
- `AnimTrigger`：提供轻量结构体（支持单帧有效或可配 `bufferSeconds` 缓冲窗口），在消费或过期时自动清零，杜绝延迟误触发。

### D2: `BlendSpace1D`、Sync Markers 与主权重事件过滤
- `BlendSpace1D` 维护按 `Position` 升序排列的 `SampleEntry(float Position, AnimationClip Clip, float RateScale = 1f, SyncMarker[] Markers = null)`（通常 2–6 个采样点）。
- 参数落在 `[s[i].Position, s[i+1].Position]` 时，令 $\alpha = (p - x_i) / (x_{i+1} - x_i)$：
  - 若两条剪辑均标注了同名 `SyncMarker`（如 `LeftFoot` / `RightFoot`），则以主权重剪辑（Leader）在当前标记区间的归一化进度驱动次权重剪辑（Follower）的采样时间，确保步态相位严格对齐；
  - 否则按归一化时间 `normalizedTime * clip.Duration` 同步推进；
  - 事件过滤策略 `EventFilterMode` 默认 `DominantOnly`（仅权重 $\ge 0.5$ 的主剪辑派发 `AnimationEvent`，可选 `All`），避免 Walk/Run 50/50 过渡时双倍脚步声。

### D3: `AvatarMask` 扁平化权重、`LayeredBlendPerBone` 与 `AdditiveBlend`
- `AvatarMask` 支持按骨骼名白名单或 `IncludeSubtree(Skeleton, string rootBoneName)` 构造，编译成与 `Skeleton` 等长的 `float[jointCount]`（`0..1` 钳位）。
- `PoseOps.BlendPerBone(basePose, overridePose, compiledWeights, layerWeight, dstPose)`：逐关节 `w = clamp(compiledWeights[j] * layerWeight, 0, 1)`，平移/缩放 `Lerp`、旋转最短路径 `Slerp`（`w == 0` 快速透传，零无谓 `Slerp`）。
- `PoseOps.ApplyAdditive(basePose, additivePose, refPose, weight, dstPose)`：
  - `T = base.T + (add.T - ref.T) * w`
  - `R = Normalize(Slerp(Identity, add.R * Inverse(ref.R), w) * base.R)`（行向量约定与 `SceneTransformMath` 对齐）
  - `S = base.S * Lerp(One, add.S / Safe(ref.S), w)`

### D4: `AnimMontage`、`MontageSlot` 与 `AnimNotifyState` 必 `End` 契约
- `AnimMontage`（`[AssetType("cascaded.animation.montage", Version = 1, Extension = ".montage")]` `.montage` JSON，含 `AssetRef<AnimationClip>` 双写引用与 `Sections[]` / `NotifyStates[]` / `BlendIn` / `BlendOut`，亦支持纯代码构造）：
  - `MontageSlot.Play(montage, startSection = null, rate = 1f)`、`JumpToSection(sectionName)`、`Stop(blendOutSeconds)`；
  - 播至末尾自动在最后 `BlendOut` 窗口内权重归零并退出，底座姿态无缝接管。
- `AnimNotifyState` 生命周期状态机（由 `NotifyStateTracker` 预分配固定数组管理，0 GC）：
  - 活跃区间 `[StartTime, EndTime]` 在帧推进时判定：新进入发 `Begin`，持续中发 `Tick(dt, normalizedProgress)`，离开区间发 `End`；
  - **强不变量**：无论 Montage 被新 Montage 顶掉、`Stop()`、跨 Section 跳出区间还是角色销毁，`NotifyStateTracker.FlushInterrupted()` **必补发 `End`**，确保游戏玩法层开关 Hitbox / 无敌帧永不泄漏。

### D5: `Inertializer`（五次多项式惯性化过渡）
- 在姿态管道下游持有 1 份固定缓冲（`prevPose`、`prevVelT`/`prevAngVel`、`offsetT`/`offsetR`/`offsetS`、`velT`/`angVel`/`velS`），内存严格 `O(JointCount)` 且 0 分配。
- 正常帧维护最近一帧的关节局部速度（有限差分，钳位最大角速度防止瞬移炸裂）；
- 当上游调用 `inertializer.Request(duration)`（如状态切换或 Montage 打断）时：
  - 下一帧收到新目标姿态 `targetPose` 后，一次性计算初始偏移 `x0 = prevPose - targetPose`（旋转为最短半球差值 `dq = prevR * inv(targetR)` 转为轴角向量）与初始速度 `v0`，按标准五次多项式（满足 $t=0$ 值/一阶导连续、$t=d$ 值/一阶导/二阶导全为 0 且单调防过冲约束 $d_{\text{eff}}$ 钳位）在后续帧平滑衰减并叠加回 `targetPose`；
  - 衰减过程中再次被 `Request(newDuration)` 打断时，以当前已衰减的混合姿态作为新的 `prevPose` 直接重算，**天然支持任意高频连招打断、零混合树嵌套**。

### D6: Component-Space `TwoBoneIK` & `LookAt`（零冗余 FK）
- 在 `SkeletonPoseEvaluator` 新增：
  - `EvaluateComponentSpace(Skeleton, ReadOnlySpan<JointLocalPose>, Span<Matrix4x4> boneModelWorlds)`（单趟拓扑序 FK）；
  - `ComputeSkinMatricesFromComponentSpace(Skeleton, ReadOnlySpan<Matrix4x4> boneModelWorlds, Span<Matrix4x4> skinMatrices)`（单趟 `invBind * boneModelWorld`）。
- `TwoBoneIK.Solve(Skeleton, Span<Matrix4x4> boneModelWorlds, int rootIdx, int midIdx, int effIdx, Vector3 targetModelPos, Vector3 poleModelPos, float weight = 1f)`：
  - 余弦定理精确求解上/下肢夹角（总长度钳位在 `[|L1-L2|+eps, (L1+L2)*(1-1e-4)]` 防奇异共线 NaN），极向量平面确定膝/肘朝向，更新三节关节及末端以下所有子孙节点的模型矩阵（一次局部前向传递）。
- `LookAtSolver.Solve(Skeleton, Span<Matrix4x4> boneModelWorlds, int jointIdx, Vector3 targetModelPos, Vector3 localForward, float maxAngleRad, float weight = 1f)`：将关节前向平滑转向目标并钳位在 `maxAngleRad` 锥内，级联更新子骨骼。

### D7: 零耦合只读遥测与编辑器只读拓扑视图
- 在 `Scripting/Managed/AnimDebugRegistry.cs` 定义纯数据记录 `AnimDebugSnapshot` 与轻量按需拉取注册表（按 `entityId` 注册只读快照提供者回调 `Func<AnimDebugSnapshot>`）：
  - 动画状态机/管道实例自身以零分配轻量字段记录最近转换信息（`LastFromState`/`LastToState`/`LastConditionExpr`/`LastTransitionTime`）；关闭监视器且未调用 CLI 时**永不构建快照对象（0 热路径开销）**；
  - 当监视器打开或首次调用 `anim.inspect` 时，按需调用注册回调即时构建 `AnimDebugSnapshot`，从而首次查询即可准确返回当前状态、Montage 权重与最近历史转换；
  - `Packages/Animation` 向 `AnimDebugRegistry` 注册提供者，`Scripting.Editor` 与 `CLI-01` 只读消费，保持 `PKG-03` 零反向依赖。
- `CLI-01` 通过现有 `EngineCommands.Register` 注册只读命令 `anim.inspect`（参数：`entityId?`, `format = "json" | "mermaid"`）：`format=json` 返回结构化拓扑+实时态 JSON 对象；`format=mermaid` 通过 `EngineCommandResult.SuccessObject(mermaidText)` 返回合法 JSON 字符串（兼容 `CommandPipeServer.cpp` 的严格 JSON 解析契约），解码后为标准 Mermaid `stateDiagram-v2` 文本。
- 编辑器只读监视器：
  - ImGui 停靠面板「动画监视器」：列出已注册角色、活跃状态与进度条、最近转换日志、Montage 槽权重、Inertializer 衰减进度，并提供只读拓扑视图访问入口；
  - `EditorWeb/src/anim-graph.ts` + `EditorWeb/anim-graph.html`：登记进 `EditorWeb/vite.config.ts` 的多页面 `rollupOptions.input`；在 `EditorProtocol.cs` 将 `anim-inspect` 加入非对象作用域命令白名单，并在 `EditorService.cs` 接入主线程分发，继续复用现有 HTTP/WebSocket 通道；页面以纯 TypeScript + SVG 做只读自动分层布局（按拓扑深度分列 + 贝塞尔有向边 + 自动捕获的条件标签 + 活跃节点/边高亮 + 滚轮缩放平移），**零编辑状态、零写盘**。

## Risks / Trade-offs

- **Inertializer 旋转过冲与 NaN 风险**：当旧速度反向极大或 `dt == 0` 时，五次多项式可能产生过冲。对策：按 UE/Bollo 标准钳位有效时长 $t_1 \le \min(d, -5 x_0 / v_0)$（当 $x_0 \cdot v_0 < 0$ 时）并限制单帧角速度上限，单测断言所有关节旋转严格单位长度、有限且无剧烈过冲。
- **跨包依赖方向**：`Scripting.Editor` 绝不直接引用 `Cascaded.Animation.dll`，只通过 `Scripting.Managed` 的纯数据 `AnimDebugSnapshot` 契约交互，由 `check_interface_encapsulation.py` 与 `PKG-03` 2D 导出守住。
