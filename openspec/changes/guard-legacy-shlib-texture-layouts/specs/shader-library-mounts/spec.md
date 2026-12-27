## ADDED Requirements

### Requirement: 挂载库记录清单版本并对旧 shLib-v1/v2 强类型绑定给出迁移诊断

着色器库挂载设施 MUST 记录每个已挂载库的清单格式版本（`shLib-v1`～`shLib-v4`）。对缺少 `target_layout`（无法证明纹理返回类型）的 `shLib-v1`/`shLib-v2` 旧库，系统 MUST 保留既有按名查询路径兼容，同时在强类型声明绑定（`CreateDeclaredShaderStruct`）或 `RequireTargetLayout` 时显式拒绝，且诊断信息 MUST 点名库名、参数块/模块、旧格式版本及重新导入迁移操作。

#### Scenario: 旧版 shLib-v2 强类型绑定被明确拒绝且按名查询保持兼容
- **WHEN** 挂载一份有效的旧版 `shLib-v2` 着色器库（不含 `target_layout`），先按名调用 `CreateShaderStruct`，再调用 `CreateDeclaredShaderStruct` 与 `RequireTargetLayout`
- **THEN** 按名查询保持可用；`CreateDeclaredShaderStruct` 与 `RequireTargetLayout` 均抛出异常，消息明确包含库名、目标块/模块、`shLib-v2` 及重新导入至新版库的提示

#### Scenario: 同布局 float4 与 uint4 纹理在双后端严格区分且迁移失败保留原库
- **WHEN** 在 Vulkan 与 D3D12 上对结构相同但纹理返回类型分别为 `Texture2D<float4>` 与 `Texture2D<uint4>` 的着色器验证错误组合、损坏重载与重导后的正确组合
- **THEN** 错误的纹理格式或错误声明组合均在绘制前拒绝（零提交）；损坏的重载库被拒绝且原已挂载库保持可用；重导为 `shLib-v4` 后正确组合在双后端均绘制并读回预期像素
