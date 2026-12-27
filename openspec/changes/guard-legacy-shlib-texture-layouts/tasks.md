## 1. 红态基线与现状核查

- [ ] 1.1 [P] [US1] 核实 `ShaderLibraryArtifact.h`、`ShaderLibraryMount.h`、`ShaderParameters.cpp` 及双后端挂载调用点，确认旧 `shLib-v2` 挂载后的版本信息缺失与泛化报错基线。
- [ ] 1.2 [P] [US1] 准备 `Texture2D<float4>` 与 `Texture2D<uint4>` 最小对照 `.slang` 夹具及旧 `shLib-v2` 样本构造测试，在改前运行记录强类型绑定诊断缺少版本与迁移指引的红态基线。

## 2. 挂载版本记录与旧库迁移诊断实现

- [ ] 2.1 [US1] 在 `ShaderLibraryArtifact::Read`、`ShaderLibraryGeneration`、`ShaderLibraryMounts` 与 `IShaderLibraryMounts` 中记录并查询挂载库的 `formatVersion`（`shLib-v1`～`shLib-v4`），保持所有既有调用点与线格式向后兼容。
- [ ] 2.2 [US1] 在 `CRenderBackend::CreateDeclaredShaderStruct` 与 `IShaderLibraryMounts::RequireTargetLayout` 中，对已挂载的 `shLib-v1`/`shLib-v2` 旧库给出明确点名库名、参数块/模块、旧格式版本与重导指引的拒绝诊断，保持旧库按名查询可用与重载失败保旧库。

## 3. 双后端验证、文档同步与编译验证

- [ ] 3.1 [US1] 在 Debug 与 RelWithDebInfo 下分别对 Vulkan 与 D3D12 运行旧 `shLib-v2` + `float4`/`uint4` 专项回归、既有 `TestShaderVersions`、`TestCachedShaderLibraries`、`TestShaderLibraryMounts`、`python Tools/run_gpu_regression.py`、`Tools/check_interface_encapsulation.py` 与 `CoreTests`。
- [ ] 3.2 [US1] 同步更新 `openspec/specs/shader-library-mounts/spec.md`、`docs/testing.md`、`docs/ROADMAP.md` 与 `docs/backlog.md`（移出 2026-12-17 旧 shLib-v2 待办并留存证据）。
- [ ] 3.3 [US1] 编译验证与修复：运行 `build.bat --offline-fetch --with-tracy --render-fixtures`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
