## ADDED Requirements

### Requirement: Vulkan 体纹理创建、上传与视图遵循三维语义

Vulkan 后端 MUST 对外部与图内 `ETextureType::e3D` 纹理按真实三维几何创建原生图像、视图与传输操作，与 D3D12 保持一致的逻辑深度与非零 mip 语义，并在提交前拒绝非法视图范围。

#### Scenario: 外部与图内非立方体 3D 纹理的多 mip 读写

- **WHEN** 在 Vulkan 后端创建非立方体多 mip `ETextureType::e3D` 纹理（包括外部上传纹理与图内临时纹理），向非零 mip 写入已知体素并以体纹理 SRV 采样该 mip 输出到可观测目标
- **THEN** 原生图像使用 `VK_IMAGE_TYPE_3D`、真实 `extent.depth` 与 `arrayLayers == 1`，视图使用 `VK_IMAGE_VIEW_TYPE_3D` 且 `layerCount == 1`，上传区域按 mip 递减深度且 `baseArrayLayer == 0`，逐体素输出与预期及 D3D12 对照一致，Vulkan 验证层零 VUID 错误

#### Scenario: 越界或 Vulkan 无法原生表达的体纹理视图被提交前拒绝

- **WHEN** 请求对 3D 纹理创建 `baseMip` 越界、`baseMip + mipCount` 超出 `mipLevels` 或包含后端无法按 3D 视图表达的部分 W 切片绑定
- **THEN** 系统在提交前报错并拒绝本次图执行，不静默回退到全范围视图，不向 GPU 提交非法命令，后续合法图可在同一后端实例继续执行
