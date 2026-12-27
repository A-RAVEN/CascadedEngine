# B6 `guard-legacy-shlib-texture-layouts` 验收记录

- 日期：2026-12-27
- 硬件环境：NVIDIA GeForce RTX 4070 Laptop GPU（Vulkan 1.4.357 / SDK 1.4.350.0 / D3D12）

## 1. 改前红态基线

新增 `TestLegacyShLibCompat`（`Test/GPUBackendTester/LegacyShLibCompatTest.inc`），将现编 `shLib-v4` 剥离 `CAEU0001` 与 `CALT0001` 尾部生成真实 `shLib-v2` 样本（配合法 SHA-256 清单），在未修改生产代码前于 Debug 下双后端运行：

```text
out/build/x64-debug/bin/GPUBackendTester.exe --backend vulkan --test TestLegacyShLibCompat -> EXIT=1
  TestLegacyShLibCompat: migration diagnostic missing required info (lib=1 item=1 ver=0 action=0): LegacyV2::TexBlock missing shader layout TexFloat.slang:texBlock->

out/build/x64-debug/bin/GPUBackendTester.exe --backend d3d12 --test TestLegacyShLibCompat -> EXIT=1
  TestLegacyShLibCompat: migration diagnostic missing required info (lib=1 item=1 ver=0 action=0): LegacyV2::TexBlock missing shader layout TexFloat.slang:texBlock->
```

确认改前 `ResolveShaderLayoutAt` / `CreateDeclaredShaderStruct` 仅返回泛化缺失布局报错，未记录 `formatVersion` 也未给出 `shLib-v2` 版本与重导迁移操作。

## 2. 改动要点

1. **版本记录与查询（`Interface/RenderInterface`）**：
   - `ShaderLibraryArtifact::Read` 新增可选出参 `std::string* formatVersion = nullptr`（完全向后兼容既有调用点）；
   - `ShaderLibraryGeneration` 暴露不可变 `std::string const formatVersion`；
   - `IShaderLibraryMounts` 新增 `MountedLibraryFormatVersion(library)` 与 `IsLegacyFormatVersion(formatVersion)`；
   - `ShaderLibraryMounts::ResolveShaderLayoutAt`、`IShaderLibraryMounts::RequireTargetLayout` 与 `CRenderBackend::CreateDeclaredShaderStruct` 对已挂载 `shLib-v1`/`shLib-v2` 旧库给出明确点名库名、参数块/模块、旧格式版本与 `Reimport shader sources to shLib-v4` 的拒绝诊断，保留旧库 `FindShaderStructData`/`CreateShaderStruct` 按名查询兼容与损坏重载保旧库。
2. **双后端 `Texture2D<uint4>` Stencil 视图真实缺陷顺带修复**：
   - `D3D12RenderBackend/private/Utils/InterfaceTranslation.h`：`ETextureAccessTypeToD3D12ResourceFlags` 补齐缺失的 `ETextureAccessType::eDepthStencil` 分支（此前传 `eDepthStencil` 丢失 `D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL` 导致 `0x80070057`）；
   - `VulkanRenderBackendNew/private/RenderBackend_Vulkan.cpp`：`CreateRenderPass` 对含 stencil 的深度模板格式镜像 `loadOp`/`storeOp` 到 `stencilLoadOp`/`stencilStoreOp`（此前硬编码 `eDontCare` 导致 `ClearDepthStencil` 清屏模板值丢弃为 0）。
3. **测试覆盖**：
   - 新增 `TestLegacyShLibCompat`（`Test/GPUBackendTester/LegacyShLibCompatTest.inc`），覆盖真实 `shLib-v2` 按名查询兼容、强类型绑定与 `RequireTargetLayout` 迁移诊断、损坏替换保旧库、升级 `shLib-v4` 后 `Texture2D<float4>` vs `Texture2D<uint4>` 跨声明拒绝、错配纹理视图（`eStencil` ↔ `RGBA8_UNORM`）零提交拒绝、正确绑定双后端真实绘制并精确读回 `(40,180,90,255)` 与 `(173,100,200,255)`。
   - `Test/GPUBackendTester/ShaderLibraryTests.inc` 补充断言 `MeshV1`～`MeshV4` 的 `MountedLibraryFormatVersion` 与 `RequireTargetLayout` 诊断中的 `shLib-v1`/`shLib-v2` 版本标识。

## 3. 验收结果

- **RelWithDebInfo 全量构建**：`.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures` → `BUILD SUCCESSFUL`（耗时 248.5s）；`ShaderSpirvProbe` 双配置同步重编通过。
- **Debug 全量构建**：`python build.py --config Debug --no-configure --offline-fetch --with-tracy` → `BUILD SUCCESSFUL`。
- **双配置双后端专项测试**：
  - `x64-debug` Vulkan & D3D12：`TestLegacyShLibCompat`（4/4 子项 PASS，0 VUID，0 D3D12 错误）、`TestShaderLibraryMounts`（PASS）、`TestShaderVersions`（PASS）。
  - `x64-relWithDebugInfo` Vulkan & D3D12：`TestLegacyShLibCompat`（4/4 子项 PASS）、`TestShaderLibraryMounts`（PASS）、`TestShaderVersions`（PASS）。
- **缓存与无编译器挂载集成**：`python -B Tools/check_shader_cache_integration.py`（覆盖 `TestCachedShaderLibraries` 双后端）在 `x64-relWithDebugInfo`（exit 0）与 `x64-debug`（exit 0）均通过。
- **常规双后端 GPU 回归**：`python -B Tools/run_gpu_regression.py` → `quiet/vulkan: pass (16 tests)`、`quiet/d3d12: pass (16 tests)`。
- **CPU 单测与封装/哈希守卫**：
  - `CoreTests.exe`（Debug & RelWithDebInfo）：PASS（exit 0）。
  - `python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug` & `out/build/x64-relWithDebugInfo`：PASS（0 violations）。
  - `python -B Tools/CodeGen/check_hash_sources.py`（463 文件，0 未知）& `--self-test`：PASS。
