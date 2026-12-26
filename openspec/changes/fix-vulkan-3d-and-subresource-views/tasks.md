## 1. 现状核对与 Vulkan 规范基线

- [ ] 1.1 [P] [US1] 核对 `VulkanTexture`、`VulkanGraphLocalResourceManager`、`VulkanGraphExecutor` 与 `VulkanResourceBindingInstance` 中所有 `e3D`、`vk::ImageType`、`vk::ImageViewType`、`subresourceRange` 与传输/屏障路径，对照 Vulkan 1.2 规范确认 3D 图像 `extent.depth`/`arrayLayers == 1`/非零 mip 与部分 W 切片的合法与拒绝边界。
- [ ] 1.2 [P] [US2] 复现改前红态：构造非立方体 3D 纹理（外部上传 + 图内读写）、identity swizzle 子 mip/子层采样、图内单通道 swizzle 采样与越界 `baseMip`/`baseLayer` 反例，记录改前失败/VUID 实测输出作为 red-green 基线。

## 2. Vulkan 3D 纹理与子资源/Swizzle 视图实现

- [ ] 2.1 [US1] 在 `VulkanRenderBackendNew` 抽取统一的纹理几何与 `GPUTextureView` 子资源范围规范化/校验助手（映射 `ETextureType` → `vk::ImageType`/`Extent3D`/`arrayLayers`/`vk::ImageViewType`，校验 `baseMip`/`baseLayer` 与剩余 `levelCount`/`layerCount` 并拒绝越界或 Vulkan 无法原生表达的部分 W 切片）。
- [ ] 2.2 [US1] 修复 `VulkanTexture::Init` 与 `VulkanTexture::UploadData` 的 `e3D` 创建、默认视图与上传拷贝区域（3D 固定 `arrayLayers = 1`、`baseArrayLayer = 0`，按 mip 级递减 `width`/`height`/`depth` 计算偏移与 `imageExtent`）。
- [ ] 2.3 [US1] 修复 `VulkanGraphLocalResourceManager` 的 `FillImageCreateInfo`、默认视图创建、别名尺寸估算（3D 深度与 mip 链）及 `VulkanGraphExecutor` 中图内 3D 纹理传输/屏障的子资源范围。
- [ ] 2.4 [US2] 修复 `VulkanTexture::GetOrCreateSampledImageView` 与 `VulkanGraphLocalResourceManager::GetTextureView(handle, view)`：仅当 swizzle 为 identity 且范围覆盖全图时复用默认视图；为外部与图内纹理按规范化 `GPUTextureView` 创建并缓存派生 `VkImageView`，确保图内派生视图在图像销毁及规划回退前完整释放。

## 3. 双后端验收、文档同步与编译验证

- [ ] 3.1 [US1] 扩展 `TestGraphVolumeViews` 与 `Tools/check_graph_volume_views.py` 覆盖 Vulkan 与 D3D12 双后端：验证非立方体多 mip 外部与图内 3D 纹理逐体素读写一致，以及越界 mip/layer、非法部分 W 切片的提交前拒绝与同实例恢复。
- [ ] 3.2 [P] [US2] 新增/扩展子资源范围与图内 swizzle 回归用例，在 Vulkan 与 D3D12 上验证 identity swizzle 非零 mip/子层采样、图内 `Internal` 纹理 `SingleChannel(eR)` 采样逐像素一致，且 Debug 模式 Vulkan 验证层零新增 VUID。
- [ ] 3.3 [US1] [US2] 复跑双后端静默 GPU 回归（`python Tools/run_gpu_regression.py`）、`CoreTests` 与受影响的图分配/别名回归，确认零回归并同步更新 `docs/testing.md` 与 `docs/backlog.md`。
- [ ] 3.4 [US1] [US2] 编译验证与修复：运行 `build.bat`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
