## Why

`docs/backlog.md` 2026-12-17 复审遗留项 #2 指出：旧版 `shLib-v1` / `shLib-v2` 着色器库不包含嵌入的 `target_layout` 元数据，其旧参数标识无法区分相同布局中纹理的返回类型（例如 `Texture2D<float4>` 与 `Texture2D<uint4>` 曾共享相同的旧布局键）。若工程挂载了旧版 `shLib-v2` 库并尝试走强类型声明绑定（`CreateDeclaredShaderStruct`）或按纹理结果类型校验绑定，目前缺少明确的版本/来源诊断提示，容易让调用方误以为缺失普通结构体或静默误配；同时需端到端证明在新版 `shLib-v4` 下 `float4` 与 `uint4` 纹理的错误组合在双后端均被明确拒绝、重导后正确组合可正常绘制，并保持旧版 `shLib-v1`/`shLib-v2` 按名查询路径的向后兼容。

## What Changes

- **旧 `shLib-v1`/`shLib-v2` 挂载记录格式版本与强类型绑定迁移诊断**：
  - 在 `ShaderLibraryArtifact::Read` 与挂载元信息（`ShaderLibraryGeneration` / `ShaderLibraryMounts`）中显式记录库清单格式版本（`shLib-v1`/`shLib-v2`/`shLib-v3`/`shLib-v4`）及是否具备可验证的纹理结果类型布局元数据。
  - 当对 `shLib-v1`/`shLib-v2` 旧库调用 `CreateDeclaredShaderStruct` 或 `RequireTargetLayout` 时，抛出明确包含**库名、参数块/模块名、检测到的旧格式版本（如 `shLib-v2`）以及重导/迁移操作指引**的诊断异常（不再只报模糊的 `missing shader library or layout`），同时保留旧库按名查询（`CreateShaderStruct` / `v1` 绑定）的向后兼容，失败迁移/重载时保留原已挂载库。
- **双后端旧库与 `float4`/`uint4` 纹理标量错配专项回归**：
  - 在 `Test/GPUBackendTester` 构造真实 `shLib-v2` 样本（剥离 `target_layout` 段的旧库 + 对应 `shLib-v2` 清单）以及含 `Texture2D<float4>` / `Texture2D<uint4>` 的新版 `shLib-v4` 着色器对，在 Vulkan 与 D3D12 上分别验证：① 旧 `shLib-v2` 强类型绑定被拒绝且诊断点名库、参数块、旧格式与重导建议，按名查询路径保持可用；② `float4` 声明绑定到 `uint4` 纹理（及反之）在双后端零提交拒绝；③ 重导为 `shLib-v4` 后正确组合可正常渲染并读回精确像素；④ 损坏/失败迁移保留原库可用。

## Non-goals

- 不破坏 `shLib-v4` 二进制线格式或历史 `shLib-v1`/`v2`/`v3` 字节基准兼容性。
- 不试图从旧 `shLib-v2` 字节码中猜测或反推缺失的纹理返回类型（严格遵循「不能从旧标识反推类型」原则）。
- 不修改现有 `CA_BIND` C# 绑定方法签名。

## Capabilities

### New Capabilities
（无）

### Modified Capabilities
- `shader-library-mounts`: 补齐挂载库格式版本记录、旧 `shLib-v1`/`shLib-v2` 强类型绑定迁移诊断（点名库/块/版本与重导操作）、`float4`/`uint4` 纹理标量错配拒绝与迁移失败保留原库契约。

## Impact

- `Interface/RenderInterface/header/ShaderLibraryArtifact.h`、`Interface/RenderInterface/header/ShaderLibraryMount.h`、`Interface/RenderInterface/private/ShaderParameters.cpp`
- `Test/GPUBackendTester/`（`ShaderVersionTests.inc` 或独立 `LegacyShLibCompatTest.inc`）及最小 Slang 夹具（`float4`/`uint4` 纹理对比）
- `openspec/specs/shader-library-mounts/spec.md`、`docs/testing.md`、`docs/ROADMAP.md`、`docs/backlog.md`
