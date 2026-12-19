## Why

同一 Tree 的 DXIL 结构化缓冲元素为 200 字节，常量缓冲内容为 260 字节。仅按类型名存储会混淆两者，且 v1 JSON 无法直接重建完整的绑定范围。

## What Changes

- 将已链接反射归一为逻辑声明、物理值布局、资源范围映射，保留使用路径、容器与编译变体。
- 让 --reflect 和 ShaderLibrary 导入消费同一描述，版本化保存并支持旧库读取。

## Capabilities

### New Capabilities

- `shader-target-layouts` — 按使用位置记录 Slang 目标布局。

### Modified Capabilities

- `shader-layout-compatibility` — 统一跨模块同名冲突和多位置布局的判据，保留 v1 查询与 v2 强类型兼容。

## Impact

S6 · 按使用位置记录 Slang 目标布局。以已升级的 Slang 2026.24.2 和现有 S1～S5 为起点。涉及 ShaderCompilerSlang、Interface/ShaderCompiler、ShaderLibraryCompiler、两端 ShaderImporter 和库序列化。

## Non-goals

不改变现有渲染调用方式，不为统一布局启用额外设备特性。
