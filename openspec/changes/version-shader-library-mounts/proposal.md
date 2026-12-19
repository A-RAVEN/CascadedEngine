## Why

同名重复挂载必须失败。当前程序只按路径查询，缺少切换库版本和保留旧程序的公开契约。S9 录制的图可能在执行前遇到新版程序，S13 还要在同一进程只更新一侧后端。

## What Changes

- 为已有挂载提供独立、显式的原子替换操作。保留首次挂载、重复名拒绝及完整性校验。
- 由库所有者提供可保活的不可变版本引用。查询、程序、布局与管线缓存使用同一代，替换失败仍能使用原库。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `shader-library-mounts` — 新增单实例换代、版本查询、旧引用寿命及失败保护要求。

## Impact

S8.5 承接 S7、S8。涉及 RenderInterface 的 IShaderLibraryMounts、ShaderLibraryArtifact、VulkanRenderBackendNew、D3D12RenderBackend、管线缓存和 GPUBackendTester。S9 消费版本引用，S13 验证双实例隔离。

## Non-goals

不增加公开 Device、全局当前库、文件监听或项目原生模块加载。参数值冻结及图内代际选择由 S9 完成。
