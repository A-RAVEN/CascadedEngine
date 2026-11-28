# Proposal: fix-editor-shlib-read-share

## Why

真实开编辑器（`CASCADED_EDITOR=1` + 真实工程根 `E:\Projects\CascadedEngine`）时，底部 dock 报「内容根不可用 `E_ASSET_ROOT`」、文件夹树一条不显。根因：源显示读 `CAAssets/VulkanShaderLibrary.shLib` 字节提源路径时用 `File.ReadAllBytes`（默认共享模式 `FileShare.Read`），与**同进程 IOManager 写批流缓存持有的 shLib 写句柄**冲突，抛「The process cannot access the file … because it is being used by another process」→ 整个 list-assets 失败。

持有者核准（对抗审查溯源-001/存在-002/一致-001）：着色器导入器 `SerializeAll → WriteBatch` 把 shLib 落盘后，`IOManager` 的 `m_OStreamCache`（`OStreamContext::m_Stream`）**提交后不关流、进程寿命常驻**（`AssetDatabase.cs:68-70`、`ResourceAssetProbe.cs:78` 既有注释直接点名这条）。渲染器 `GetOrLoadResource<ShaderLibrary>` 只经 IOBatch 读、`ifstream` 在 `SubmitAndWait` 内读完即关，**不长期持句柄**——早先草稿归因给渲染器是错的，已改。

`unified-content-resource-model` 与 `editor-code-source-display` 的验收都用**临时 shLib 夹具**（未被写流缓存持有），所以没暴露这个真实持锁场景。同仓库 `AssetDatabase.cs:64-72` 早就用 `FileShare.ReadWrite` 规避同型冲突——shLib 源映射这处读漏照了这个写法。

## What Changes

- `Scripting/Managed/Editor/EditorService.cs` 主线程读 shLib 字节处（`TryCollectShaderSourceFiles` 内 `File.ReadAllBytes(shaderLibraryFullPath)`，1459 行）改为 `FileStream` + `FileShare.ReadWrite` + 读循环，照 `AssetDatabase.ReadAllBytes` 既有写法。
- 补一条**能失败的红态测试**：用 Win32 `CreateFileW` 持锁 **D3D12** shLib（源路径超集，含 `Shaders/Shared`）时源映射仍可读、`Shaders/Shared.slang` 仍在（修前红、修后绿；吞异常跳过被锁库的实现也红）。

## Capabilities

### Modified Capabilities
- `editor-code-source-display`: shader-library 源映射的主线程读 shLib MUST 用 `FileShare.ReadWrite` 容忍共享相容的持有句柄（已 flush、句柄仍开），持锁时仍产源条目、不报 `E_ASSET_ROOT`；独占持有者仍显式失败、不静默。

## Impact

- `Scripting/Managed/Editor/EditorService.cs`（1459 一处读共享模式；1994 是 `ServeStatic` 读 editor-web 静态页，与本修复无关、不动）。
- `Test/GPUBackendTester/Main.cpp`（`TestCodeSourceDisplay` 增持锁红态段，C++ 用 Win32 `CreateFileW`）。
- 不改注册表/绑定面/前端；绑定基线不变。