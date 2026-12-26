# texture-swizzle-honoring Specification

## Purpose
TBD - created by archiving change fix-imgui-font-whitebox. Update Purpose after archive.
## Requirements
### Requirement: 双后端忠实应用采样 swizzle
Vulkan 与 D3D12 后端对绑定到采样管线的图像（包含外部纹理与图内 `Internal` 临时纹理），SHALL 忠实应用接口请求的 `GPUTextureSwizzle` 与 `GPUTextureView` 子资源范围（`baseMip`、`mipCount`、`baseLayer`、`layerCount`）：Vulkan 将 swizzle 翻译成 `vk::ComponentMapping` 并写入 `vk::ImageViewCreateInfo::components`，且仅当 swizzle 为 identity 且子资源范围覆盖全图时才复用默认全范围视图；D3D12 将其编码进 `Shader4ComponentMapping` 与对应子资源视图。同一视图描述在两个后端 SHALL 产生相同的通道重排与子资源读取结果；越界子资源范围 MUST 被拒绝而非提交非法原生视图。

#### Scenario: Vulkan 绑定 SingleChannel(R) 的 R8 纹理
- **WHEN** 一张 `E_R8_UNORM` 图像（外部或图内 `Internal`）按 `GPUTextureSwizzle::SingleChannel(EColorChannel::eR)` 绑定到采样管线
- **THEN** Vulkan 获取的图像视图 `components.{r,g,b,a}` 都映射到源 R，使得 shader 采样 `.aaaa` 读到 R 通道（字形覆盖率），而非常量 1.0，外部与图内路径结果一致

#### Scenario: Vulkan identity swizzle 忠实应用子资源范围
- **WHEN** 一张多 mip 或多层图像按 identity swizzle（默认）且指定非全范围的 `(baseMip, mipCount, baseLayer, layerCount)` 绑定
- **THEN** Vulkan 创建或复用对应子资源范围的视图（不短路返回全范围 `m_ImageView`），shader 采样的结果与所选 mip/layer 内容一致；当范围覆盖整张纹理时仍直接复用默认视图，无行为回归

#### Scenario: 双后端对同一 swizzle 与子资源范围结果一致
- **WHEN** 两个后端被设置相同的 `GPUTextureSwizzle` 与合法子资源视图（如 `SingleChannel(eR)` 或非零 `baseMip`/`baseLayer`）
- **THEN** 两者对同一份纹理的采样结果一致（Vulkan 走 `vk::ComponentMapping` + 精确 `subresourceRange`，D3D12 走 `Shader4ComponentMapping` + 对应 SRV）

#### Scenario: 越界子资源范围在提交前被拒绝
- **WHEN** 调用方传入 `baseMip >= mipLevels`、`baseLayer >= layers` 或 `base + count` 超出纹理范围的 `GPUTextureView`
- **THEN** 后端拒绝该视图并报告诊断，不触发 `VUID-VkImageViewCreateInfo-subresourceRange-01718` / `06725` 或非法描述符提交

### Requirement: IMGUI 字体非白块（直因收敛）
同一份 IMGUI 字体纹理经 swizzle 处理后，SHALL 在两个后端都渲染出可读字形而非实心白块。Vulkan 侧经 `SingleChannel(R)` 修正后，`Imgui.slang` 的 `.aaaa` SHALL 读回字形覆盖率。

#### Scenario: Vulkan IMGUI 渲染字形
- **WHEN** TestIMGUI 在 Vulkan 后端运行，字体纹理为 `E_R8_UNORM` 且采样 view 为 `SingleChannel(eR)`
- **THEN** 渲染结果中标题/菜单文字呈可辨字形（非实心一块），与 D3D12 参考一致

#### Scenario: D3D12 参照不受影响
- **WHEN** 同一 change 后 D3D12 后端运行 TestIMGUI
- **THEN** D3D12 原本正确的字形行为保持不变（无回归）

