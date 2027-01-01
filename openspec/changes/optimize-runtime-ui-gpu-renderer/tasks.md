# Tasks: optimize-runtime-ui-gpu-renderer (`UI-PERF`)

## 1. Cross-Backend Draw Indexing & Unified Uniform Buffer

- [ ] 1.1 [US2] 实测验证 `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang` 在 Vulkan（SPIR-V）与 D3D12（DXIL）双后端下通过统一 `StructuredBuffer<UiDrawData>` 按 `drawIndex` 索引的方案（`SV_StartInstanceLocation` 或 4B 每实例索引流），同步更新 `Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang` 并重编样例双后端着色器，确认多条不同偏移/变换的 UI 命令与 `PhysicsSandbox3D` HUD 在双后端渲染像素完全一致。
- [ ] 1.2 [US1-2] 重构 `Packages/RuntimeUI/RuntimeUiGpuRenderer.cs`：
  - 将 `whiteTexture`、几何 VB/IB、纹理与统一 `UiDrawData` 上传全部并入当帧 `frame.Graph`（使用 `ReadOnlySpan<byte>` 精确切片重载并彻底移除 `ExecuteGraphWithResult(upload)`）；
  - 将逐 DrawCall 的 `uniformSlots` 替换为单一按需扩容的 `unifiedUniformBuffer` 与内容变更跳过逻辑；
  - 将着色器反射结果缓存绑定到渲染器实例与 `shaderPath`（在 `shaderPath` 变更或重置/`Dispose` 时失效，不使用逐帧变化的 `frame.Device` 对象哈希），消除每帧 `FindShaderRootStructData` 与 LINQ。

## 2. Texture-Keyed `ShaderStruct` Cache, `DrawCallBatch` Merging & Metrics

- [ ] 2.1 [US2] 在 `RuntimeUiGpuRenderer.cs` 实现按 `textureId` 缓存的 `ShaderStruct`（随纹理释放与统一 Uniform 缓冲扩容自动失效/重建），并将连续同纹理的 `DrawCall`（保留逐条显式 `Scissor`）合并到同一个 `DrawCallBatch`；最小化每帧托管数组分配。
- [ ] 2.2 [US1-2] 基于真实生产执行计数暴露只读统计属性（`LastDrawCallCount`、`LastBatchCount`、`LastExtraUploadSubmissions`、`LastShaderStructAllocations`，禁止写死常量）并确保多会话切换（Play → Stop → Play）与 `Dispose()` 下所有缓存资源零泄漏、零悬空。

## 3. Dual-Backend Stress Verification, SDK Staging & Gates

- [ ] 3.1 [US1-2] 在 `Test/GPUBackendTester/`（`TestRuntimeUiGpu` 或新增 `TestRuntimeUiBatching`）增加 200+ 动态控件压测与回归用例，在 Vulkan 与 D3D12 双后端实测断言 `LastExtraUploadSubmissions == 0`、`LastShaderStructAllocations == 0`（稳态）、`LastBatchCount << LastDrawCallCount`、显式 `Scissor` 裁剪正确与双后端像素一致。
- [ ] 3.2 [US1-2] 前台执行双配置 `python build.py --config RelWithDebInfo` 与 `Debug`（验证绑定锁 0 变更、0 问题），重新编译/打包 `Packages/RuntimeUI` 与 `Tools/stage_engine_sdk.py`，运行全量静默门禁（`GPUBackendTester` 双后端 RuntimeUI 回归、`check_standalone_player.py`、`check_external_project.py` 7e RuntimeUI 外部项目 E2E、`check_interface_encapsulation.py` 双配置、`check_editor_launcher.py`）与真桌面 `--interactive` 门禁，整理证据后归档。
