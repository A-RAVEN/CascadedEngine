## Context

`GPUTextureDescriptor` 使用 `layers` 表示数组层数，并在 `textureType == ETextureType::e3D` 时以 `layers` 承载逻辑深度；`GPUTextureView` 表达 `(baseMip, mipCount, baseLayer, layerCount, swizzle)`。GM-10A 复审已在 `Interface/RenderInterface` 与 `D3D12RenderBackend` 上补齐 3D 体纹理的非零 mip 校验、SRV/UAV 视图范围及 `TestGraphVolumeViews` 回归，但 `VulkanRenderBackendNew` 存在多处系统性缺口：

1. **外部 3D 创建与视图**：`VulkanTexture::Init` 将 `e3D` 的逻辑深度填进 `arrayLayers`（或未在 3D 路径固定 `arrayLayers = 1` 与 `extent.depth = descriptor.layers`），创建 `m_ImageView` 时仅在 `eCubeMap` / `e2DArray` / `e2D` 间分支且 `layerCount = descriptor.layers`（违反 Vulkan 3D 图像 `layerCount == 1` 规范）。
2. **外部 3D 上传**：`VulkanTexture::UploadData` 同时按 `layer = 0..arrayLayers-1` 循环又将 `mipDepth` 设为 `m_Descriptor.layers`，既重复计算 $D^2$ 体积，又向 3D 图像提交非零 `baseArrayLayer`，且未按 mip 级递减 `mipDepth = max(1u, depth >> mip)`。
3. **图内 3D 创建与视图**：`VulkanGraphLocalResourceManager` 的 `FillImageCreateInfo` 硬编码 `vk::ImageType::e2D` 与 `extent.depth = 1`，默认视图仅在 `e2DArray` / `e2D` 间分支；`GetTextureView(handle, view)` 对 `Internal` 纹理直接忽略调用方 `GPUTextureView`。
4. **子资源范围与 swizzle 视图**：`VulkanTexture::GetOrCreateSampledImageView` 在默认 identity swizzle 时直接返回全范围 `m_ImageView`，丢弃 `baseMip`/`mipCount`/`baseLayer`/`layerCount`；未对 `baseMip`/`baseLayer` 越界进行拒绝或边界校验，`levelCount`/`layerCount` 的剩余量计算也未扣除 `baseMip`/`baseLayer`。

## Goals / Non-Goals

**Goals:**
- 让 Vulkan 后端在外部与图内 `e3D` 纹理创建、默认与自定义 `VkImageView`、上传/复制区域、布局屏障上完全符合 Vulkan 1.2 规范，并与 D3D12 对非立方体 3D 纹理和非零 mip 读写的行为一致。
- 让 Vulkan 外部与图内（`Internal`）纹理均按完整的 `GPUTextureView`（含 `baseMip`/`mipCount`/`baseLayer`/`layerCount`/`swizzle`）获取或缓存视图，消除 identity 短路丢子资源、内部纹理丢 swizzle 和越界 VUID 隐患。
- 将 `TestGraphVolumeViews` 与子资源/swizzle 视图用例扩展到双后端并接入验证层（Debug）零 VUID 验收。

**Non-Goals:**
- 不修改 `CRenderBackend` / `GPUGraph` / `GPUTextureView` 的公开 C++ 或 C# 绑定签名。
- 不改变 `Readback(ImageHandle, ...)` 仅支持单 mip/单层/非 MSAA 2D 纹理的既有契约。
- 不在 Vulkan 侧新增 3D 渲染目标（2D array slice 附件）或稀疏/压缩 3D 纹理支持。

## Decisions

1. **统一的 Vulkan 纹理几何与视图规范化助手**
   - 在 `VulkanRenderBackendNew` 内部集中提供一处 `ETextureType` → `(vk::ImageType, vk::Extent3D, arrayLayers, vk::ImageViewType)` 与 `GPUTextureView` → `vk::ImageSubresourceRange` 的推导与校验助手，由 `VulkanTexture`、`VulkanGraphLocalResourceManager` 与 `VulkanGraphExecutor` 共同调用，避免外部与图内路径再次分叉。
   - **3D 规则**：`ETextureType::e3D` 固定 `imageType = vk::ImageType::e3D`、`extent = {width, height, layers}`、`arrayLayers = 1`、`viewType = vk::ImageViewType::e3D`；`eCubeMap` 维持 `e2D` + `eCubeCompatible` + `eCube`（或层数 > 6 时 `eCubeArray`）；其余按 `e1D`/`e2D` 与 `layers > 1` 映射。
   - **子资源范围与越界规则**：校验 `baseMip < mipLevels` 与（非 3D 时）`baseLayer < layers`（3D 纹理的 `VkImageSubresourceRange` 固定 `baseArrayLayer = 0, layerCount = 1`；对于非完整 W 切片的 3D SRV/UAV 约束，对齐 `Interface/RenderInterface` 既有 `ShaderResourceValidation` 规则：Vulkan 不支持在单个 `VK_IMAGE_VIEW_TYPE_3D` 上表达部分 W 切片，须在提交前明确拒绝无法原生表达的请求而非静默忽略）。当 `mipCount == 0 || mipCount == ~0u` 时取 `mipLevels - baseMip`；指定具体计数时校验 `baseMip + mipCount <= mipLevels`（layer 同理），越界在提交/视图创建前报错并拒绝，避免触发 `VUID-VkImageViewCreateInfo-subresourceRange-01718` / `06725`。

2. **取消丢弃子资源范围的 identity 短路，复用全范围视图仅当范围与 swizzle 同时等价**
   - 仅当 `view.swizzle == GPUTextureSwizzle::Create()` **且** 解析后的 `(baseMip == 0, levelCount == mipLevels, baseLayer == 0, layerCount == effectiveLayers)` 与默认全范围视图完全等价时，才直接复用 `m_ImageView`（或图内默认 `resource->imageView`）。
   - 只要子资源范围是子集或 swizzle 非 identity，均走按规范化 `GPUTextureView` 键控的派生视图缓存；图内资源在 `ManagedGPUResource`（或执行器视图表）中随该次图执行生命周期统一销毁派生视图，避免泄露。

3. **修复 `UploadData` 与图内传输/屏障对 3D 纹理的 subresource 与 extent 递减**
   - `VulkanTexture::UploadData` 中当 `is3D == true` 时外层数组循环次数为 `1`（`baseArrayLayer = 0, layerCount = 1`），内层按 `mip = 0..mipLevels-1` 同步递减 `mipWidth = max(1u, width >> mip)`、`mipHeight = max(1u, height >> mip)`、`mipDepth = max(1u, depth >> mip)`，并按 `mipWidth * mipHeight * mipDepth * bpp` 推进 `bufferOffset`。
   - 同步核查 `VulkanGraphExecutor` 中图内图像上传（`vkCmdCopyBufferToImage`）与管线屏障（`vk::ImageMemoryBarrier`）对 `e3D` 的 `extent.depth`、`layerCount = 1` 及 mip 级递减，确保外部与图内路径一致。

4. **双后端可失败验证矩阵**
   - 复用现有 `TestGraphVolumeViews` 与 `Tools/check_graph_volume_views.py` 扩展到 Vulkan，在非立方体（如 4×3×5、多 mip）外部与图内体纹理上验证非零 mip 写入、完整体 SRV 采样与逐体素读回，同时覆盖越界 `baseMip`/`baseLayer`、非法部分 W 切片的提交前拒绝。
   - 新增/扩展子资源与内部 swizzle 用例：对多 mip / 多层 2D 纹理以 identity swizzle 仅采样指定 mip 或指定 layer，并对图内（`Internal`）单通道纹理施加 `GPUTextureSwizzle::SingleChannel(eR)`，在 Vulkan 与 D3D12 上完成像素对拍与 Debug 验证层零 VUID 核对。

## Risks / Trade-offs

- **Vulkan 3D UAV 部分 W 切片与 D3D12 的 API 差异** → D3D12 `D3D12_TEX3D_UAV` 原生支持 `FirstWSlice`/`WSize`，而 Vulkan `VkImageView` 对 `VK_IMAGE_VIEW_TYPE_3D` 固定 `baseArrayLayer = 0, layerCount = 1`（若要绑定单个 2D 切片需 `VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT` + `VK_IMAGE_VIEW_TYPE_2D_ARRAY` 视图，但 Slang `RWTexture3D` 仍要求 3D 视图维度）。本设计在实施前核查 Vulkan 规范与 Slang SPIR-V `OpTypeImage Dim=3D` 约束：完整 mip 体读写由两端原生支持；对 Vulkan 无法用 3D 视图表达的部分 W 切片，须核对并给出明确契约与拒绝诊断，绝不静默读写整层冒充局部切片。
- **图内派生视图缓存生命周期** → 图内派生 `VkImageView` 必须严格在对应 `VkImage` 销毁前释放，且回退/重建布局撤销旧图内资源时同步清理，避免验证层报告对象泄露或悬空引用。
- **历史 `VK_IMAGE_CREATE_ALIAS_BIT` 与 3D 图像内存需求** → 图内 3D 纹理进入 `VulkanResourceAliasing` 两阶段需求查询时，需确认 `CalculateTextureSize` 与真实 `vkGetImageMemoryRequirements` 对 3D 深度与 mip 链一致，不低估单池/虚拟块需求。
