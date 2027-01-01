# skeletal-animation-and-gpu-skinning Specification

## Purpose
定义可选托管动画包 `Packages/Animation`（`Cascaded.Animation.dll`）的运行时骨骼动画采样、交叉淡入混合、事件与骨骼挂点、多核 FK 求值、单 `StructuredBuffer` 同图合并上传与双后端 GPU 线性混合蒙皮着色渲染契约，以及编辑器 Inspector 非破坏性预览与独立发布验证要求。

## ADDED Requirements

### Requirement: Optional Zero-Binding-Lock Animation Package (`Packages/Animation`)
引擎 SHALL 以独立纯托管可选包 `Packages/Animation`（`Cascaded.Animation.dll`）提供骨骼动画运行时与 GPU 蒙皮渲染能力，不修改 C++ `CA_BIND()` 绑定锁文件，且不引用该包的纯 2D 或静态 3D 工程零额外载荷并可经 `PKG-03` 干净剔除。

#### Scenario: Optional package builds, registers in project tooling, and stages without native binding lock changes
- **WHEN** 构建 `Packages/Animation/Cascaded.Animation.csproj`、经 `Tools/cascaded_project.py` 引用 `"Animation"` 包并运行 `Tools/stage_engine_sdk.py`
- **THEN** 产出 `Cascaded.Animation.dll` 与随包着色器 `SkinnedLit.slang` 并可被外置工程正常引用，且 `Tools/CodeGen/interface-ids.lock` 与 `Tools/CodeGen/binding-methods.lock` 保持 0 字节变更

#### Scenario: Non-animated project prunes animation package cleanly
- **WHEN** 未引用 `Packages/Animation` 的 2D 或静态 3D 工程经 `Tools/export_standalone.py --prune-assets` 导出
- **THEN** 发布产物中不包含 `Cascaded.Animation.dll`，且三通道静态依赖审计通过

### Requirement: Accurate SoA Animation Sampling, Crossfade Blending, Events, and Bone Sockets
`AnimationSampler` 与 `Animator` SHALL 支持 `CAAN` 动画剪辑的 `Step`、`Linear`（含最短路径 `Quaternion.Slerp`）与 `CubicSpline` 采样、O(1) 顺序关键帧游标缓存、双剪辑交叉淡入混合（缺失轨道回退 `.skel` 绑定局部姿态）、精确帧区间（含循环绕回）动画事件派发与 `TryGetBoneWorldMatrix` 骨骼挂点查询。

#### Scenario: Interpolation modes match analytical reference within tolerance
- **WHEN** 对包含 `Step`（含精确命中关键帧边界与末关键帧）、`Linear`（跨半球四元数旋转）与 `CubicSpline`（三元组 Hermite，仅切线项乘以 $\Delta t$）轨道的 `.anim` 资产在任意时间点采样
- **THEN** 输出的局部 `Translation` / `Rotation` / `Scale` 与 glTF 2.0 附录 C 解析参考值误差不超过 `1e-4`；`Linear` 与 `Crossfade` 旋转沿同半球最短弧线插值并保持单位长度，`CubicSpline` 保留原始样条切线语义并输出单位四元数

#### Scenario: Crossfade blends two clips smoothly and falls back missing tracks to bind pose
- **WHEN** `Animator.Play(clipB, crossfadeSeconds: 0.25f)` 在 `clipA` 播放中途触发并推进至 `t = 0.125s`
- **THEN** 两个剪辑均覆盖的关节输出权重 `0.5` 的 `Lerp`/`Slerp` 混合姿态，仅一方未覆盖的关节使用 `.skel` 的 `BindLocalPose` 参与混合，混合完成后仅保留 `clipB`

#### Scenario: Animation events fire exactly once across loop wraparound
- **WHEN** 循环剪辑在 `t = 0.95s`（`Duration = 1.0s`）放置事件 `FootstepA`、在 `t = 0.05s` 放置事件 `FootstepB`，且单帧推进 `dt = 0.15s`（跨越循环边界到达 `0.10s`）
- **THEN** 本帧按时间顺序精确触发 `[FootstepA, FootstepB]` 各一次，无漏发、无重复触发

#### Scenario: Bone socket world matrix matches animated skeletal hierarchy
- **WHEN** 对非对称父子旋转与平移的骨骼角色推进动画后调用 `Animator.TryGetBoneWorldMatrix("Hand_R", out worldMatrix)`
- **THEN** 返回的 `worldMatrix` 与 CPU 拓扑 FK 乘以实体世界矩阵的参考结果误差不超过 `1e-4`

### Requirement: Multi-Core Topological FK Evaluation and Single-Graph Merged GPU Skin Upload
`ScriptTaskScope`、`SkeletonPoseEvaluator` 与 `SkinnedMeshGpuRenderer` SHALL 提供基于现有引擎 Worker 池的通用分块并行原语 `ParallelFor`，利用 `.skel` 拓扑序实现无递归单趟 FK 并行求值，并将全部可见实例的蒙皮矩阵合并上传至单一可 2× 扩容的 `StructuredBuffer<float4x4>`（并入当帧 `frame.Graph`，零额外同步提交、稳态零 `ShaderStruct` 分配）。

#### Scenario: Parallel multi-character FK matches serial evaluation bit-for-bit
- **WHEN** 场景中存在多个驱动不同剪辑/时间偏移的 `Animator` 实体并执行 `AnimationSystem.Update(dt)`
- **THEN** 通过 `ScriptTaskScope.ParallelFor` 并行求值产出的全部 `SkinMatrix[]` 与串行逐个求值完全一致，且稳态每帧不分配逐角色结果数组

#### Scenario: Multi-instance GPU skin upload merges into single frame graph upload
- **WHEN** 多个 `SkinnedMeshRenderer` 在单帧内渲染且总骨骼数触发扩容与后续稳态帧
- **THEN** 全部蒙皮矩阵经单一 `StructuredBuffer<float4x4>` 一次合并上传至当帧 `frame.Graph`（额外同步提交次数 = `0`），稳态帧 `ShaderStruct` 分配次数 = `0`，且双后端 Validation Layer 报告 `0` 错误

### Requirement: Dual-Backend GPU Linear-Blend Skinning Verified Against CPU Reference
`SkinnedLit.slang` 与 `SkinnedMeshGpuRenderer` SHALL 在不改动原生 `VertexInputFormat` 枚举的前提下（以两个 `eR32_UInt` 属性传入打包 `ushort4` 关节索引并在着色器解包），在 Vulkan 与 D3D12 双后端以与 CPU 行向量约定等价的矩阵上传布局执行 4 骨骼线性混合蒙皮（位置与法线同步变换、零权重安全回退绑定态），其渲染结果必须与 CPU 参考蒙皮在双后端像素级一致。

#### Scenario: Asymmetric skinned rig renders identically on Vulkan and D3D12 and matches CPU oracle
- **WHEN** 使用非对称旋转与平移的两级以上骨骼蒙皮网格在绑定态、动画关键帧、交叉淡入中点与多实例各自不同姿势下分别于 Vulkan 与 D3D12 离屏渲染并读回像素
- **THEN** 双后端实际像素覆盖位置均与 CPU 参考蒙皮投影坐标一致（容差 ≤ 1 像素），且 Vulkan 与 D3D12 对应帧输出一致、无矩阵转置或法线翻转缺陷

#### Scenario: Missing or unbound Animator falls back safely to bind pose
- **WHEN** 实体挂载了 `SkinnedMeshRenderer` 但未挂载 `Animator`，或剪辑引用 `AssetRef<AnimationClip>.IsEmpty` / 无效
- **THEN** 渲染器为其填充单位蒙皮矩阵并正常绘制静态绑定态网格，不发生 GPU 越界读取或崩溃

### Requirement: Non-Destructive Editor Inspector Preview and Standalone Export Verification
编辑器 Inspector SHALL 支持对 `SkinnedMeshRenderer` / `Animator` 进行 `.skel` / `.anim` 子资产拖放绑定与非破坏性时间轴剪辑预览（播放/暂停/拖动不污染已保存 `.scene`），且含骨骼动画的工程经 `Tools/export_standalone.py --prune-assets` 导出后能在 `CascadedPlayer.exe` 双后端正常播放。

#### Scenario: Inspector preview scrubs animation without dirtying scene asset
- **WHEN** 用户在编辑器 Inspector 中对带 `Animator` 的实体拖动剪辑预览时间轴或点击播放/暂停并随后保存或切换选择
- **THEN** SceneView 实时呈现对应时间点的蒙皮姿态，且预览状态不会将场景标记为脏或把临时预览时间写入 `.scene` 文件

#### Scenario: Exported standalone player runs skinned animation without source glTF files
- **WHEN** 含骨骼角色与动画剪辑的测试工程经 `Tools/export_standalone.py --prune-assets` 导出并在 Vulkan 与 D3D12 后端启动 `CascadedPlayer.exe`（支持 `--background-input`）
- **THEN** 独立播放器成功加载 `Cascaded.Animation.dll` 与 `.mesh`/`.skel`/`.anim` 资产并逐帧推进蒙皮渲染，且发布目录零 `.gltf`/`.glb` 源文件残留
