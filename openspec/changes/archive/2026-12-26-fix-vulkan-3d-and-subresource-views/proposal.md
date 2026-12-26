## Why

GM-10A 复审已修补 D3D12 的体纹理视图与非零 mip W 切片行为，但 Vulkan 后端在 3D 体纹理与子资源视图上仍存在明确实现缺陷：图内图像创建与默认视图硬编码为 2D/2DArray，外部 `e3D` 纹理将逻辑深度错误写入 `arrayLayers` 且 `UploadData` 按 `layers × layers` 重复提交非法非零 `baseArrayLayer`；同时 `VulkanTexture::GetOrCreateSampledImageView` 在默认 identity swizzle 时直接短路返回全范围视图（丢弃 `baseMip`/`mipCount`/`baseLayer`/`layerCount`）且未 clamp 越界输入，图内纹理绑定还忽略调用方传入的 swizzle 与子资源视图。这导致双后端在 3D 纹理、非零 mip/子层采样与内部单通道采样上无法保持语义一致，并潜伏 Vulkan 验证层 VUID 错误。

## What Changes

- 统一 Vulkan 外部纹理（`VulkanTexture`）与图内临时纹理（`VulkanGraphLocalResourceManager`）的原生 `e3D` 创建：`vk::ImageType::e3D` 使用真实 `extent.depth` 且 `arrayLayers = 1`，默认与派生视图使用 `vk::ImageViewType::e3D`，正确推导 mip 递减深度与子资源范围。
- 修复 `VulkanTexture::UploadData` 与图内图像传输/屏障路径对 `e3D` 纹理的拷贝区域与布局转换，避免按 `arrayLayers` 重复计算深度或设置非法非零 `baseArrayLayer`。
- 修正 `VulkanTexture::GetOrCreateSampledImageView` 与 `VulkanGraphLocalResourceManager::GetTextureView(handle, view)`：支持外部与图内纹理按 `(baseMip, mipCount, baseLayer, layerCount, swizzle)` 创建/缓存真实视图，移除丢弃子资源范围的 identity 短路，对 `baseMip`/`baseLayer` 越界进行显式拒绝或安全规范化，并正确计算剩余 `levelCount`/`layerCount`。
- 复用并扩展双后端体纹理与子资源视图测试（含非立方体 3D 纹理、非零 mip 读写、子 mip/子层采样及图内单通道 swizzle），在 Vulkan 与 D3D12 上完成逐体素/逐像素对拍与验证层零 VUID 验收。

## Non-goals

- 不改动 `CRenderBackend` / `GPUGraph` / `GPUTextureView` 的公开 C++ 或 C# 绑定签名，不新增 C# 绑定面。
- 不扩展 `Readback(ImageHandle, ...)` 支持 3D / 多 mip / 多层纹理直接读回（保持 `resource-readback` 既有 2D 单层单 mip 约束，体纹理测试沿用着色器写出至可观测输出或缓冲读回）。
- 不修改 D3D12 已在 GM-10A 复审通过的体纹理与视图逻辑，仅将其作为双端对拍参照。
- 不引入新的 3D 压缩格式或稀疏体纹理支持。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-execution`：将体纹理非零 mip 与 3D 视图/读写校验从 D3D12 扩展为双后端（Vulkan 与 D3D12）一致要求，覆盖图内与外部体纹理、上传区域及越界拒绝。
- `texture-swizzle-honoring`：补齐图内（Internal）纹理采样 swizzle 一致性，并要求 identity swizzle 路径同样忠实应用 `GPUTextureView` 的 mip/layer 子资源范围与越界约束。
- `vulkan-resource-aliasing`：要求 Vulkan 图内别名/临时纹理创建与默认视图按 `ETextureType` 推导 `vk::ImageType`（含 `e3D`）、真实 `extent.depth`/`arrayLayers` 与 `vk::ImageViewType`，不再硬编码 2D/2DArray。

## Impact

- 影响模块：`VulkanRenderBackendNew`（`VulkanTexture`、`VulkanGraphLocalResourceManager`、`VulkanGraphExecutor`、`VulkanResourceBindingInstance`）、`Test/GPUBackendTester`（`GraphVolumeViewsTest.inc` 及子资源视图测试）、`Tools/check_graph_volume_views.py`。
- 同步关闭 `docs/ROADMAP.md` 的「Vulkan 体纹理待办」与 `docs/backlog.md` 中 `fix-imgui-font-whitebox` 遗留的 4 条纹理视图与 subresource 潜伏项。
