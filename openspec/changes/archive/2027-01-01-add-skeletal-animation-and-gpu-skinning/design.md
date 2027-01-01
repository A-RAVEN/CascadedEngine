# Design: Skeletal Animation Runtime, Blending & Dual-Backend GPU Skinning (`ANIM-02`)

## Context

- `ANIM-01` 已提供确定性二进制资产：
  - `.mesh`（`CAMH`：分离 `PositionStream` + `AttributeStream` + 可选 `SkinStream`，其中每顶点 4 骨骼 `ushort4 Joints` + `float4 Weights`）；
  - `.skel`（`CASK` v1：拓扑有序 `ParentIndices[N]` 满足 `parent[i] < i`、`JointNames[N]`、`BindLocalTRS[N]`、`InverseBindMatrices[N]`）；
  - `.anim`（`CAAN` v1：SoA `T`/`R`/`S` 关键帧数组 + 插值模式 `Step`/`Linear`/`CubicSpline` + `AnimationEvent[]` + `TargetSkeletonGuid`）。
- 引擎已在 `UI-PERF` 验证了零额外同步提交的「单 2× 扩容 `StructuredBuffer` + `ReadOnlySpan<byte>` 同帧 `GPUGraph` 合并上传 + 按需缓存 `ShaderStruct`」模式，并在阶段 5 具备面向场景的 `ScriptTaskScope`（当前提供 `RunAsync`/`ParallelMapAsync`，本 change 在其所属模块补齐通用 `ParallelFor` 分块并行执行以消除结果数组分配）与 `PKG-03` 可选程序集静态裁剪护栏。
- 本设计将整套骨骼动画运行时与 GPU 蒙皮渲染封装为独立可选托管包 `Packages/Animation`（`Cascaded.Animation.dll`），零 C++ 绑定锁变更、零侵蚀静态 3D / 2D 工程。

## Goals / Non-Goals

- **Goals**:
  1. 零 C++ ABI / 绑定锁变更，交付纯托管可选包 `Packages/Animation`（含双后端 `SkinnedLit.slang` 着色器），完整接入 SDK 分发与 `PKG-03` 导出裁剪。
  2. 提供高精度、零稳态 GC 分配的 `AnimationSampler`（`Step`/`Linear`/`CubicSpline` + 游标缓存）、双剪辑 `Crossfade`（同半球最短路径 `Slerp`）、帧间事件派发（含循环绕回）与 `TryGetBoneWorldMatrix` 骨骼挂点查询。
  3. 借助 `.skel` 拓扑序实现无递归单趟 FK，并在 `ScriptTaskScope` 补齐通用 `ParallelFor` 以在多角色场景下并行求值，再经单一 2× 扩容 `StructuredBuffer<float4x4> skinMatrices` 同图一次合并上传到 GPU。
  4. 提供双后端（Vulkan / D3D12）一致的 4 骨骼线性混合蒙皮着色器，并以 CPU 参考蒙皮真值 + 双后端像素读回钉死矩阵主序、法线旋转、交叉淡入与多实例隔离。
  5. 在编辑器 Inspector 提供非破坏性剪辑预览（播放/暂停/拖动时间轴）及资产浏览器子资产拖放绑定，并在独立播放器（`CascadedPlayer.exe`）跑通导出端到端验证。
- **Non-Goals**:
  - 不在本 change 实现复杂可视化动画状态机编辑器（Animator Graph）、混合树（2D Blend Tree）、分层遮罩（Avatar Mask）、IK 或物理布娃娃（留作后续在 `Packages/Animation` 内按需叠加的高层能力）。
  - 不在本 change 实现硬件光追蒙皮 BLAS Refit（但保留分离 `PositionStream` 与 CPU/GPU 蒙皮矩阵契约以便后续直接消费）。

## Decisions

### D1. 可选包边界：`Packages/Animation`（`Cascaded.Animation.dll`）
- 参照 `Packages/Math3D` 与 `Packages/RuntimeUI` 的项目结构：
  - `Packages/Animation/Cascaded.Animation.csproj`：引用 `Scripting.Managed`（支持 `$(GameHostAssembly)` SDK 模式）与 `Cascaded.AssetGenerator` 分析器；
  - `Packages/Animation/Resources/Shaders/SkinnedLit.slang`：包内附带标准蒙皮着色器，在 `Tools/stage_engine_sdk.py`（`SUPPORTED_PACKAGES` 新增 `"Animation"`）与 `Tools/cascaded_project.py`（`CANONICAL_PACKAGES` 与包资源/着色器复制链同步新增 `"Animation"`）两处登记，确保新建/外置工程与 SDK 均能无缝装配；
  - `SkinnedMeshRenderer` 与 `Animator` 中的网格/骨架/剪辑字段均使用标准 `AssetRef<Mesh>` / `AssetRef<Skeleton>` / `AssetRef<AnimationClip>`（GUID + 冻结路径双写），沿用既有导出路径冻结机制以兼容零清单发布包；
  - 零 C++ 原生 DLL 依赖、零 `CA_BIND()` 新增；纯 2D / 静态 3D 工程不引用此包即完全零开销，且 `PKG-03` 导出审计验证未引用工程产物零 `Cascaded.Animation.dll`。

### D2. 矩阵主序与坐标系单一事实源（消除转置陷阱）
- **明确约定**（必须由 CPU/GPU 双向单元测试钉死，杜绝重复转置或乘反）：
  - **CPU 侧统一行向量约定**（与 `Scripting/Managed/Scene/SceneTransformMath.cs` `Local * ParentWorld` 一致）：
    - `CASK`（`.skel`）中的 `InverseBindMatrices` 在读取为 `System.Numerics.Matrix4x4` 时按行向量矩阵加载（与 glTF 列主序 16 floats 的内存序在 `Matrix4x4` 下的转置关系由 `CASK` 编解码器与单测显式固定）；
    - `worldM[j] = localM[j] * worldM[parent[j]]`（根节点为 `localM[j]`）；
    - `skinM[j]  = inverseBind[j] * worldM[j]`（行向量先乘 `inverseBind` 回到关节局部空间，再乘 `worldM` 到模型空间：`v_skinned = v_local * inverseBind * worldM`）；
  - **GPU 上传单次转换**：`CAResources/Shaders/InstancedStaticMesh.hslang` 使用 `mul(localToWorld, float4(position, 1.0))`（列向量右乘），且 `Samples/PhysicsSandbox3D/CAResources/Game/SandboxRenderer.cs` 已确立行向量 `Matrix4x4` 上传至 `StructuredBuffer<float4x4>` 时执行一次显式转置的先例；`SkeletonPoseEvaluator` 在写入 GPU 暂存缓冲时执行同一套单次 `Matrix4x4.Transpose(skinM[j])` 打包为 64B `float4x4`，使着色器中 `mul(skinM, float4(position, 1.0))` 与 CPU 参考 `Vector3.Transform(position, skinM)` 数学完全等价；
  - 单测必须构造 **非对称、非均匀旋转 + 非零平移的父子两级骨骼**（对称或纯单位矩阵会掩盖转置错误！），将 CPU 端参考蒙皮 `v_world = Σ w_k * Vector3.Transform(v_local, skinM[j_k])` 乘以实体世界矩阵后，与 GPU 着色器在 Vulkan/D3D12 两侧实际绘制出的屏幕像素位置逐项比对。

### D3. 高性能采样、游标缓存、Crossfade 与事件语义
- **轨道采样（`AnimationSampler`）**：
  - 每个 `Animator` 为当前与过渡剪辑维护可复用游标数组 `int[] _keyframeCursors`（按需扩容一次，稳态零分配）；
  - 边界与游标区间统一采用左闭右开 `[times[c], times[c + 1])`（首帧前钳位到 `0`、到达或超过末关键帧 `t >= times[last]` 钳位到 `last`）：顺序前进时先检查 `times[c] <= t && t < times[c + 1]`，命中即 O(1) 返回；否则退回二分查找，避免 `Step` 模式在恰好到达 `times[c + 1]` 时误返回上一帧值；
  - `Step`：直接取当前左端点关键帧 `c` 的值（到达末关键帧取 `last`）；
  - `Linear`：`Translation`/`Scale` 线性插值，`Rotation` 取点积符号翻转保证同半球最短弧线后执行 `Quaternion.Slerp`；
  - `CubicSpline`：读取 `ANIM-01` `CAAN` 明确存储的 `(inTangent, value, outTangent)` 三元组，按 Khronos glTF 2.0 规范附录 C 执行标准三次 Hermite 插值（**仅切线项乘以区间 $\Delta t$**：$p(s) = (2s^3-3s^2+1)v_k + \Delta t(s^3-2s^2+s)b_k + (-2s^3+3s^2)v_{k+1} + \Delta t(s^3-s^2)a_{k+1}$），旋转输出做单位化且不强行改写原始样条曲线的切线符号。
- **Crossfade 交叉淡入**：
  - `Animator.Play(AssetRef<AnimationClip> clipRef, float crossfadeSeconds = 0f, bool loop = true)`：当 `crossfadeSeconds > 0` 且当前已有激活姿态时，将当前剪辑移入 `PreviousLayer`、新剪辑置入 `CurrentLayer`，随 `dt` 线性推进 `blendAlpha ∈ [0, 1]`，逐关节对局部 `TRS` 执行 `Lerp` / 同半球最短弧线 `Slerp`，完成后释放 `PreviousLayer`；
  - 某剪辑未覆盖的关节自动回退到 `.skel` 的 `BindLocalPose[j]`，避免残留上一段动作的脏姿态。
- **动画事件（`AnimationEvent`）**：
  - `Advance(float dt)` 推进时间从 `prevTime` 到 `nextTime`：
    - 非循环：触发满足 `prevTime <= e.Time < nextTime`（或抵达末尾 `e.Time == Duration`）的事件；
    - 循环绕回：拆分 `[prevTime, Duration)` 与 `[0, wrappedNextTime)` 两段按时间顺序触发，避免跨圈漏发；
    - `dt == 0` 或显式 `Scrub(time)` 预览拖动默认不重复触发游戏玩法事件。

### D4. 无递归拓扑 FK、`ScriptTaskScope.ParallelFor` 多核求值与骨骼挂点
- `Skeleton` 资产加载时（由 `ANIM-01` `CASK` 格式保证并在加载器二次校验）满足 `ParentIndices[i] < i`（根节点为 `-1`）。
- 单角色求值无递归调用栈（行向量约定，见 D2）：
  ```text
  for j = 0 .. jointCount - 1:
      localM    = ComposeTRS(localPose[j])
      worldM[j] = parent[j] < 0 ? localM : localM * worldM[parent[j]]
      skinM[j]  = invBind[j] * worldM[j]
  ```
- **在 `ScriptTaskScope` 补齐通用 `ParallelFor` 与多角色批调度（`AnimationSystem`）**：
  - 在 `Scripting/Managed/ScriptTaskScope.cs` 所属模块新增通用分块并行原语 `ParallelFor(int count, Action<int, int, CancellationToken> body, CancellationToken token = default)`，沿用既有引擎原生 Worker 池（`ScriptTaskBridge`）与场景取消/生命周期约束，直接回调 `[start, end)` 分块供调用方写入预分配缓冲（避免 `ParallelMapAsync` 每帧分配 `TResult[]`），零 C++ `CA_BIND()` 变更；
  - 当帧活跃 `Animator` 数量 `<= 1` 时直接主线程求值避免调度开销；`>= 2` 时调用 `scene.Tasks.ParallelFor(activeCount, ...)` 在引擎原生 Worker 池并行计算所有 `Animator` 的本地采样、混合与 `WorldPose`/`SkinMatrix`（每个角色写入各自不重叠切片，零锁竞争、零主线程回写冲突）；
  - 渲染提交与 `TryGetBoneWorldMatrix(jointName, out worldMatrix)` 在主线程紧接 `ParallelFor` 汇合后执行，读取 `worldM[jointIndex] * entityWorldMatrix`，让武器/特效挂点与蒙皮网格在同帧严格零延迟对齐。

### D5. 单 `StructuredBuffer<float4x4>` 同图合并上传与 `SkinnedLit.slang`
- **缓冲池（`SkinnedMeshGpuRenderer`）**：
  - 维护单一可扩容 `StructuredBuffer<float4x4> skinMatrices`（初始容量如 256 矩阵 = 16 KB，超出时按 `max(required, cap * 2)` 几何扩容并延迟释放旧缓冲）；
  - 每帧将全部可见 `SkinnedMeshRenderer` 的 `skinM[]` 按 D2 约定经单次 `Transpose` 顺序写入可复用 CPU 暂存数组 `_stagingMatrices`，并记录每个实例的 `skinMatrixOffset` 与 `jointCount`；
  - 将整个有效字节段 `MemoryMarshal.AsBytes(_stagingMatrices.AsSpan(0, totalMatrices))` 以 **单次上传节点** 直接挂入当帧 `frame.Graph`（完全复用 `UI-PERF` 的同图上传契约：额外同步提交 = 0、稳态每帧 `ShaderStruct` 分配 = 0）；
  - 若 `SkinnedMeshRenderer` 未绑定 `Animator` 或剪辑无效，自动填充单位矩阵切片（绑定态），避免 GPU 越界读或全黑崩坏。
- **顶点与片元着色器（`SkinnedLit.slang`）**：
  - 顶点输入流严格对齐 `ANIM-01` 的 `CAMH` 布局及引擎现有 `VertexInputFormat`（`Common.h` 仅支持浮点向量、RGBA8 UNorm 与单分量 `eR32_UInt`，零 C++ RHI 改动）：
    - Slot 0：`POSITION`（`eR32G32B32_SFloat`）
    - Slot 1：`NORMAL`（`eR32G32B32_SFloat`）、`TEXCOORD0`（`eR32G32_SFloat`）、可选 `TANGENT`（`eR32G32B32A32_SFloat`）
    - Slot 2（24B `SkinStream`，仅蒙皮管线绑定）：`BLENDINDICES0`（`eR32_UInt`，打包 `joint0 | (joint1 << 16)`）、`BLENDINDICES1`（`eR32_UInt`，打包 `joint2 | (joint3 << 16)`）、`BLENDWEIGHT`（`eR32G32B32A32_SFloat`）；在顶点着色器以 `uint4(p0 & 0xFFFFu, p0 >> 16, p1 & 0xFFFFu, p1 >> 16)` 零损解包 4 个 `ushort` 关节索引；
  - 蒙皮公式：
    ```hlsl
    uint4 joint = uint4(packed0 & 0xFFFFu, packed0 >> 16u, packed1 & 0xFFFFu, packed1 >> 16u);
    float wSum = weight.x + weight.y + weight.z + weight.w;
    float4x4 skinM = (wSum > 1e-5)
        ? (weight.x * skinMatrices[skinOffset + joint.x] +
           weight.y * skinMatrices[skinOffset + joint.y] +
           weight.z * skinMatrices[skinOffset + joint.z] +
           weight.w * skinMatrices[skinOffset + joint.w])
        : float4x4(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1);
    ```
  - 同步对 `position` 与 `normal`（使用 `(float3x3)skinM` 并重归一化；负缩放场景使用安全法线变换）执行 `mul(skinM, ...)` 蒙皮，再乘以实例 `localToWorld` 与相机 `viewProj`，进入现有光照模型；同时经 Slang 编译验证 Vulkan（SPIR-V）与 D3D12（DXIL）双后端零警告通过。

### D6. 编辑器 Inspector 预览（非破坏性）与独立发布联动
- **Inspector 控件（`Scripting.Editor.dll`）**：
  - 对含 `SkinnedMeshRenderer` / `Animator` 的实体展示 `AssetRef<Mesh>`、`AssetRef<Skeleton>`、`AssetRef<AnimationClip>` 字段（复用 `ReferenceFields` 及 `ANIM-01` 二进制校验分支，直接接受资产浏览器展开子资产拖放）；
  - 提供「预览播放 / 暂停」按钮与 `[0, Duration]` 时间轴滑块（Scrub）：预览状态仅保存在编辑器临时会话内存中（**不标记场景脏、不写入 `.scene` 文件**），离开选中或启动试玩时自动复位至实体配置态；
  - 试玩态（Play Mode）与 `CascadedPlayer.exe` 统一驱动真实 `AnimationSystem.Update(dt)`。

## Risks / Trade-offs

- **矩阵主序与 Slang `mul()` 差异**：这是 GPU 蒙皮最高频隐蔽 Bug。规避措施：强制用「非对称 2 骨骼旋转 + 平移 + 挂点」单测在 CPU 与双后端（Vulkan/D3D12）同时核对渲染屏幕坐标像素与挂点变换。
- **单顶点流 vs 多顶点流布局对齐**：`ANIM-01` 将 `CAMH` 的 `PositionStream`、`AttributeStream` 与 `SkinStream` 拆分为光追友好的结构化流；`ANIM-02` 的 `SkinnedMeshGpuRenderer` 必须与现有 `GPUGraph` 顶点缓冲绑定契约精确对齐（按多流绑定或与后端实测支持的顶点布局无缝衔接，不强行破坏既有静态网格管线）。
- **大骨骼数与跨帧扩容回收**：2× 扩容时旧 GPU `StructuredBuffer` 必须沿用引擎既有帧延迟回收机制，禁止在 GPU 仍引用时同步释放（双后端 Validation Layer 0 errors 为硬门槛）。
