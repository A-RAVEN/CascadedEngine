# runtime-ui-gpu-batching Specification

## Purpose
定义 `Packages/RuntimeUI` `RuntimeUiGpuRenderer` 的同帧上传合并、统一 `UiDrawData` 缓冲索引、按纹理合批与 `ShaderStruct`/着色器反射缓存契约，消除复杂动态 UI 下的额外同步提交与逐 DrawCall 资源分配开销，同时保持 Vulkan 与 D3D12 双后端像素严格一致。

## ADDED Requirements

### Requirement: 同帧合并上传与零额外同步图提交

`RuntimeUiGpuRenderer` 在 `RenderOverlay` / `RenderToTarget` 执行期间 MUST 将全部新增纹理、编译几何与统一 `UiDrawData` 缓冲的上传操作直接录制到当帧 `frame.Graph` 的渲染 Pass 之前，MUST NOT 在每帧动态 UI 更新时额外创建并同步调用 `frame.Device.ExecuteGraphWithResult(upload)`。

#### Scenario: 动态 UI 每帧更新坐标与内容时额外上传提交数为零
- **WHEN** 在包含持续变化进度条、动态文本与位移控件的 RuntimeUI 场景中连续渲染多帧（Vulkan 与 D3D12）
- **THEN** `LastExtraUploadSubmissions` MUST 恒为 `0`，且渲染输出像素完整反映每帧最新内容，无撕裂、黑块或旧帧残留

### Requirement: 统一 Uniform 缓冲、按纹理合批与 ShaderStruct / 反射缓存

`RuntimeUiGpuRenderer` MUST 将整帧全部 UI 绘制命令的 `UiDrawData` 写入单一按需扩容的 `GPUBuffer`，按 `textureId` 缓存复用 `ShaderStruct`，在渲染器实例生命周期内按 `shaderPath` 缓存着色器反射结果（避免每帧重复查询，亦不依赖每帧重建的 `frame.Device` 包装哈希），并将连续共享同一纹理的多个 `DrawCall`（保留逐 `DrawCall` 显式 `Scissor`）合并到同一个 `DrawCallBatch`：
- 稳态动态帧（无新纹理且统一 Uniform 缓冲未扩容）下，每帧 `CreateShaderStruct` 调用数 MUST 为 `0`，且不得为每条 `DrawCall` 创建独立 96B `GPUBuffer`；
- 连续使用同一纹理的 N 条绘制命令 MUST 合并为单个 `DrawCallBatch`（`LastBatchCount` 严格等于连续纹理切换段数而非总 DrawCall 数）；
- 仓库内共用该渲染器的着色器副本（`Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang` 与 `Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang`）MUST 同步升级索引协议并验证像素零回归。

#### Scenario: 200+ 动态控件压测验证合批效率、零稳态 ShaderStruct 分配与双后端像素一致
- **WHEN** 在 Vulkan 与 D3D12 双后端渲染包含 200+ 个带不同偏移/裁剪矩形/颜色的动态 RuntimeUI 元素（共享少量纹理），连续运行多帧并对比读回像素与统计读数
- **THEN** 稳态帧 `LastExtraUploadSubmissions == 0`、`LastShaderStructAllocations == 0`、`LastDrawCallCount >= 200` 且 `LastBatchCount` 显著小于 `LastDrawCallCount`（按纹理切换合批）；同时 Vulkan 与 D3D12 渲染结果一致，既有 `TestRuntimeUiGpu`、`PhysicsSandbox3D` 与 `check_external_project.py` 100% 零回归
