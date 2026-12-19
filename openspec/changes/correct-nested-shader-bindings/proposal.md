## Why

两端导入器能累计元素数，但图执行阶段使用的下标仍可能错误。Vulkan 忽略父偏移，D3D12 缺少内层宽度因子。

## What Changes

- 从共享范围映射产生两端的描述符位置、数量、类型和图资源访问。
- 校验直接采样器数组、父子下标、常量实际复制长度与独立空间。

## Capabilities

### New Capabilities

- `nested-shader-bindings` — 修正两端嵌套描述符与常量写入。

### Modified Capabilities

无。

## Impact

S8 · 修正两端嵌套描述符与常量写入。依赖 S6、S7。涉及 VulkanRenderBackendNew、D3D12RenderBackend、ShaderImporter、图资源绑定实例。

## Non-goals

不在本项修复编译器产出的非法 SPIR-V，不把后端描述符类型暴露给上层。
