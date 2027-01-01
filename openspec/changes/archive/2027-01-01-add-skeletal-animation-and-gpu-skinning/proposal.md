# Proposal: Skeletal Animation Runtime, Blending & Dual-Backend GPU Skinning (`ANIM-02`)

## Why

- `ANIM-01` 打通了前后端分离的模型/动画导入管线，并稳定产出确定性的 `.mesh`（可选蒙皮流 + 光追友好位置流）、`.skel`（拓扑序 `CASK`）与 `.anim`（SoA `CAAN`）运行时资产，但引擎尚无运行时骨骼动画采样、淡入混合、蒙皮矩阵求值与双后端（Vulkan / D3D12）GPU 蒙皮着色渲染通路，也无法在编辑器 Inspector 中直接预览或试玩带动画的角色。
- 遵循引擎「核心精简、高级能力以可选包按需装配」的原则，动画系统必须做成纯托管可选包 `Packages/Animation`（`Cascaded.Animation.dll`），做到 **零 C++ `CA_BIND()` 绑定锁变更**、纯 2D 或无动画 3D 工程可完整裁剪（联动 `PKG-03`），同时在 `ScriptTaskScope` 补齐无冗余结果数组分配的分块并行执行原语 `ParallelFor`（沿用引擎原生 Worker 池），并与单图合并零额外同步提交的可扩容 `StructuredBuffer` 架构结合完成每帧 FK 与蒙皮矩阵上传。

## What Changes

1. **可选纯托管动画包 `Packages/Animation`（`Cascaded.Animation.dll`，0 C++ 绑定锁变更）**：
   - 新增独立包 `Packages/Animation/Cascaded.Animation.csproj`（遵循 `Packages/Math3D` / `Packages/RuntimeUI` 相同约定，支持 repo 内与独立 SDK 引用），并在 `Tools/stage_engine_sdk.py`（`SUPPORTED_PACKAGES`）与 `Tools/cascaded_project.py`（`CANONICAL_PACKAGES` 与包着色器复制链）同步登记；纯 2D 或静态 3D 工程不引用时零载荷、`PKG-03` 导出静态护栏可干净裁剪。
   - **数据结构与组件**：
     - `SkinnedMeshRenderer` 组件：采用既有 `AssetRef<Mesh>` / `AssetRef<Skeleton>` 双写引用（GUID + 冻结路径，兼容无清单独立发布包）、材质槽引用、可选 `Animator` 关联、蒙皮边界盒保守扩张与矩阵槽偏移；
     - `Animator` 组件：采用 `AssetRef<Skeleton>` 与默认/当前 `AssetRef<AnimationClip>`、播放速率、循环模式、权重混合状态（支持 `Play(clipRef, crossfadeSeconds)` 双剪辑交叉淡入）、以及公开骨骼挂点查询 `TryGetBoneWorldMatrix(string jointName, out Matrix4x4 worldMatrix)` 与帧内动画事件回调 `AnimationEventRaised`。
2. **高性能 CPU 动画采样、混合、FK 与 `ScriptTaskScope.ParallelFor` 多核批处理**：
   - **O(1) 顺序游标 SoA 轨道采样器**：支持 `CAAN` 中的 `Step`（左闭右开 `[times[c], times[c + 1])` 与末关键帧规则）、`Linear`（平移/缩放线性插值，旋转最短路径 `Quaternion.Slerp`）与 `CubicSpline`（按 glTF 2.0 规范消费 `(inTangent, value, outTangent)` 三元组与正确 Hermite 切线 $\Delta t$ 缩放 + 旋转归一化）；利用每轨道关键帧时间游标缓存实现连续播放 O(1) 定位，回跳/循环时退回二分查找。
   - **Crossfade 交叉淡入混合与动画事件**：平滑过渡两个姿态（`T/S` `Lerp`、`R` 同半球最短路径 `Slerp`，缺轨道关节回退 `.skel` `BindLocalPose`）；单帧时间推进严格触发 `[prevTime, currTime)` 区间（含循环绕回）内的 `AnimationEvent`，不漏发也不重复触发。
   - **拓扑序无递归 FK 与 `ScriptTaskScope.ParallelFor` 多核求值**：利用 `.skel` 保证的 `parentIndex < jointIndex` 拓扑序单趟线性循环按与 `SceneTransformMath.cs` 一致的行向量约定计算 `WorldPose[i] = LocalPose[i] * WorldPose[parent]` 与 `SkinMatrix[i] = InverseBindMatrix[i] * WorldPose[i]`；在 `Scripting/Managed/ScriptTaskScope.cs` 新增通用分块并行原语 `ParallelFor`（沿用既有 Worker 池、写入调用方预分配扁平缓冲、零 C++ 绑定变更），多活跃 `Animator` 场景并行求值。
3. **单图合并上传与双后端（Vulkan / D3D12）GPU 线性混合蒙皮**：
   - **单 `StructuredBuffer<float4x4>` 动态池（`SkinnedMeshGpuRenderer`）**：每帧收集所有可见 `SkinnedMeshRenderer` 的 `SkinMatrix[]`，按现有 `InstancedStaticMesh.hslang` / `SandboxRenderer.cs` 一致的矩阵上传布局连续打平到单一 2× 几何扩容的 `StructuredBuffer<float4x4> skinMatrices`，以 `ReadOnlySpan<byte>` 精确字节切片在当帧 `frame.Graph` 中一次合并上传（额外同步提交 = 0，稳态 `ShaderStruct` 分配 = 0）；逐实例通过 `InstanceSkinOffset` + `ModelMatrix` 索引各自骨骼段，无硬编码上限。
   - **双后端蒙皮着色器（`Packages/Animation/Resources/Shaders/SkinnedLit.slang`）**：保持 `CAMH` 24B `SkinStream` 布局，以引擎现有原生支持的两个 `VertexInputFormat::eR32_UInt` 属性传入打包的 4 个 `ushort` 关节索引并在顶点着色器经位掩码/移位解包，配合 `float4` 权重执行 4 骨骼线性混合蒙皮（位置与法线/切线同步变换，处理零权重回退到单位矩阵），复用现有 `CameraData.hslang` / `GlobalDirectLighting.hslang` / `MeshMaterial.hslang` 光照与阴影契约，兼容 Vulkan 与 D3D12 双后端编译和执行（零 C++ RHI / 绑定锁变更）。
   - **CPU 参考蒙皮真值校验（Oracle）**：在单测中实现与着色器数学等价的 CPU 蒙皮参考函数，比对关键帧顶点世界坐标、骨骼挂点矩阵与 Vulkan/D3D12 实际读回像素色（含静止绑定态、中间帧、交叉淡入态及多实例各自独立姿势）。
4. **编辑器 Inspector 剪辑预览与独立发布端到端验证**：
   - 在 `Scripting.Editor.dll` Inspector 中支持选中含 `Animator` / `SkinnedMeshRenderer` 的实体查看与绑定 `.skel` / `.anim`（可直接接收 `ANIM-01` 资产浏览器展开后的子资产拖放），并提供 **预览播放/暂停/时间轴拖动（Scrub）与切换剪辑**（编辑态预览不污染已保存场景数据，试玩态与独立播放器走完整 `Animator` 更新）；
   - 通过 `Tools/export_standalone.py --prune-assets` 导出含骨骼角色动画的独立测试工程并在 `CascadedPlayer.exe`（Vulkan + D3D12 + 后台模式）验证播放渲染正确且零 `.glb` 源文件残留。

## Capabilities

### New Capabilities
- `skeletal-animation-and-gpu-skinning`: 定义可选包 `Packages/Animation` 的骨骼动画运行时采样/混合/事件/挂点契约、`scene.Tasks.ParallelFor` 多核 FK 求值、单 `StructuredBuffer` 合并上传与双后端 `SkinnedLit.slang` GPU 线性混合蒙皮渲染契约，以及编辑器 Inspector 预览与独立发布验证要求。

### Modified Capabilities
- （无既有主规范破坏性变更：`interface-ids.lock` / `binding-methods.lock` 保持零改动；纯静态网格与现有 `PhysicsSandbox3D` / 2D 工程不受影响。）

## Impact

- **Affected Components**: `Scripting/Managed/ScriptTaskScope.cs`（新增通用 `ParallelFor` 同步分块并行原语，0 绑定锁变更）、新增 `Packages/Animation/`（`Cascaded.Animation.csproj`、`SkinnedMeshRenderer.cs`、`Animator.cs`、`AnimationSampler.cs`、`SkeletonPoseEvaluator.cs`、`SkinnedMeshGpuRenderer.cs`、`Resources/Shaders/SkinnedLit.slang`）、`Scripting/Managed/Editor/`（Inspector `Animator` / `SkinnedMeshRenderer` 展示与预览控件）、`Tools/stage_engine_sdk.py`、`Tools/cascaded_project.py`、`Tools/export_standalone.py`、`Test/GameInputTests/`（`SkeletalAnimationTests` + GPU 双后端蒙皮像素回归测试）。
- **Binding & ABI Impact**: **0 changes** to `Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock`。
- **Risk**: 中——需确保矩阵主序（行主序 vs 列主序、`System.Numerics.Matrix4x4` 与 Slang `mul` 约定）在 CPU FK、InverseBindMatrix 与双后端着色器之间 100% 一致，以 CPU 参考真值 + 非对称骨骼旋转/平移测试用例钉死转置陷阱。
