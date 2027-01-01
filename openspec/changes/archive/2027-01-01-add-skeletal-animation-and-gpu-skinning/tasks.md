# Tasks: add-skeletal-animation-and-gpu-skinning (`ANIM-02`)

## 1. Optional Animation Package & Runtime Core (Sampling, Blending, Events, Parallel FK)

- [x] 1.1 [US1] 新增纯托管可选包 `Packages/Animation/Cascaded.Animation.csproj`（零 C++ 绑定锁变更），定义基于 `AssetRef<Mesh>`/`AssetRef<Skeleton>`/`AssetRef<AnimationClip>` 双写引用的 `SkinnedMeshRenderer`、`Animator` 组件与场景序列化字段，并同步登记至 `Tools/stage_engine_sdk.py`（`SUPPORTED_PACKAGES`）、`Tools/cascaded_project.py`（`CANONICAL_PACKAGES` 与包着色器复制）及 `PKG-03` 裁剪清单。
- [x] 1.2 [US2] 实现 `AnimationSampler`（`CAAN` SoA 轨道 `Step` 左闭右开与末帧钳位、`Linear` 最短路径 `Slerp`、`CubicSpline` 三元组 Hermite 且仅切线项乘 $\Delta t$ + O(1) 关键帧游标缓存）、`Animator` 双剪辑 Crossfade（缺轨道回退 `.skel` `BindLocalPose`）、跨循环边界精确 `AnimationEvent` 派发与 `TryGetBoneWorldMatrix` 骨骼挂点查询。
- [x] 1.3 [US3] 在 `Scripting/Managed/ScriptTaskScope.cs` 补齐通用分块并行原语 `ParallelFor`（沿用现有 Worker 池、写入调用方预分配缓冲、零 C++ 绑定变更）；实现 `SkeletonPoseEvaluator` 无递归拓扑序 FK（统一 `SceneTransformMath.cs` 行向量约定 `worldM = localM * parentWorldM`、`skinM = inverseBind * worldM`）与 `AnimationSystem` 多角色并行求值，统一 GPU 上传单次 `Transpose` 布局。

## 2. Single-Graph Merged GPU Upload & Dual-Backend Skinning Shader

- [x] 2.1 [US3-4] 实现 `SkinnedMeshGpuRenderer`：单一 2× 几何扩容 `StructuredBuffer<float4x4> skinMatrices`、`ReadOnlySpan<byte>` 同帧 `frame.Graph` 单次合并上传（额外同步提交 = 0、稳态 `ShaderStruct` 分配 = 0）、无 `Animator`/空剪辑自动回退单位矩阵绑定态与安全延迟缓冲回收。
- [x] 2.2 [US4] 新增 `Packages/Animation/Resources/Shaders/SkinnedLit.slang`（保持 24B `SkinStream`，以两个现有 `eR32_UInt` 顶点属性传入打包 `ushort4` 关节索引并在顶点着色器位解包，4 骨骼线性混合蒙皮位置/法线同步变换、零权重保护，复用现有 `CameraData`/`GlobalDirectLighting`/`MeshMaterial` 光照契约），接入工程/包着色器编译链，验证 Vulkan 与 D3D12 双后端编译零警告。

## 3. Editor Inspector Preview, CPU Oracle Pixel Regression & Standalone Export Verification

- [x] 3.1 [US5] 在 `Scripting.Editor.dll` Inspector 支持 `SkinnedMeshRenderer`/`Animator` `AssetRef<T>` 字段展示与 `ANIM-01` 展开子资产拖放绑定，并实现非破坏性剪辑预览（播放/暂停/时间轴 Scrub，不污染 `.scene` 脏状态与存盘）。
- [x] 3.2 [US1-5] 新增 CPU 单元测试（`SkeletalAnimationTests`：三种插值解析真值含 `Step` 边界与 `CubicSpline` 切线 $\Delta t$、跨半球最短路径 `Slerp`、Crossfade + 绑定态回退、跨循环事件、非对称两级骨骼挂点、多角色 `ScriptTaskScope.ParallelFor` vs 串行逐比特一致）及 Vulkan/D3D12 双后端 GPU 蒙皮离屏像素回归（对照 CPU 参考蒙皮验证绑定态/关键帧/淡入中点/多实例独立姿势 + 零额外提交计数 + Validation 0 errors）。
- [x] 3.3 [US5] 端到端验证含骨骼动画工程经 `Tools/export_standalone.py --prune-assets` 导出后在 `CascadedPlayer.exe`（Vulkan + D3D12 + `--background-input`）正常渲染且零 `.glb` 残留，确认无动画工程零 `Cascaded.Animation.dll` 泄漏；完成双配置构建（验证绑定锁 0 变更）、全套静默 + 后台 `--interactive` + 显式 `--input-mode foreground` 门禁与双独立复审后归档。
