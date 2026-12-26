## ADDED Requirements

### Requirement: 图内纹理类型与维度按描述符推导

`VulkanGraphLocalResourceManager` 在创建图内临时/别名图像及其默认或派生视图时，SHALL 根据 `GPUTextureDescriptor::textureType` 动态设置 `vk::ImageType`、`extent.depth`、`arrayLayers` 与 `vk::ImageViewType`，SHALL NOT 将所有图内纹理硬编码为 2D 或 2DArray。

#### Scenario: 图内 3D 纹理进入别名与需求查询

- **WHEN** 一张 `ETextureType::e3D`、`layers > 1` 的图内临时纹理参与两阶段真实需求查询、放置绑定与默认视图创建
- **THEN** 临时查询对象与正式图像均使用 `vk::ImageType::e3D`、`extent.depth == descriptor.layers`、`arrayLayers == 1`，默认视图使用 `vk::ImageViewType::e3D` 且 `layerCount == 1`，尺寸估算与真实内存需求保持一致

#### Scenario: 图内派生视图随图执行生命周期释放

- **WHEN** 图内纹理在同一次图执行中请求了非默认 swizzle 或非全范围子资源视图
- **THEN** `VulkanGraphLocalResourceManager` 创建并复用对应 `VkImageView`，并在该次图执行存储退休或规划回退销毁图像前完整销毁所有派生视图，不产生对象泄露或悬空引用
