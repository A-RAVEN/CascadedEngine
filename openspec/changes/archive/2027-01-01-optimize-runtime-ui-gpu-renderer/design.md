# Design: Optimize RuntimeUI GPU Renderer Bridge (`UI-PERF`)

## Context

- `Packages/RuntimeUI/RuntimeUiGpuRenderer.cs` 当前在每次存在任何几何/纹理/Uniform 变动时都会新建临时 `GPUGraph` 并同步调用 `frame.Device.ExecuteGraphWithResult(upload)`，同时为每条 `DrawCmd` 分配独立 96B `GPUBuffer`、`byte[96]` 数组、临时 `ShaderStruct` 与独立 `DrawCallBatch`。
- 引擎 `GPUGraph` 本身支持在同一张 `frame.Graph` 中先 `ScheduleData` / `Finalize` 再 `Rast(pass)`，图编译器会自动插入传输到渲染所需的资源屏障与布局转换；同时 `DrawCall.DrawIndexed(indexCount, instanceCount, indexOffset, vertexOffset, firstInstance)` 已在公开绑定面就绪，且 Vulkan 后端已启用 `VK_KHR_shader_draw_parameters`（`DrawParameters`）。

## Goals / Non-Goals

- **Goals**:
  1. 彻底消除动态 UI 更新时的额外同步 `ExecuteGraphWithResult(upload)` 提交（并入当帧 `frame.Graph`，额外提交数 `1 → 0`）。
  2. 将逐 DrawCall 的 N 个 96B `GPUBuffer` 收敛为 1 个按需 2 倍扩容的统一 `StructuredBuffer<UiDrawData>`，稳态每帧仅 1 次合并上传且零 `byte[96]` 分配。
  3. 按 `textureId` 缓存 `ShaderStruct` 并将连续同纹理 `DrawCall` 合并到同一个 `DrawCallBatch`（稳态每帧 `CreateShaderStruct == 0`，每条 `DrawCall` 仍保留精确显式 `Scissor` 防 Vulkan sticky scissor）。
  4. 缓存着色器反射与托管上传暂存缓冲，在 Vulkan 与 D3D12 双后端保持像素严格等价并通过 200+ 动态元素压测门禁。
- **Non-Goals**:
  - 不改 RmlUi 内部布局引擎，不修改 `CRenderBackend` / `GPUGraph` 公开 C++ 契约与 CodeGen 绑定锁。
  - 不合并不同纹理的图集（保持现有 `LoadTexture`/`GenerateTexture` 独立纹理缓存，合批按连续相同 `textureId` 执行）。

## Decisions

### D1. 同帧 `frame.Graph` 合并上传（零额外同步提交）
- 将 `whiteTexture` 初始化、新增 `CompiledGeometry` 的 VB/IB `ScheduleData`、新增纹理的 `ScheduleData` + `Finalize(eSampled)` 以及统一 `UiDrawData` 缓冲的 `ScheduleData` 全部直接录制到 `frame.Graph` 上（在 `frame.Graph.Rast(uiPass)` 之前）。
- **边界保障**：
  - 保留 `RuntimeUiGpuRenderer` 的生命周期安全：新增 GPU 资源登记进缓存字典仅在录制路径不抛异常时提交；旧几何/纹理的 `Dispose()` 仍在当帧释放列表中处理（底层 `shared_ptr` 仍由在途图保活）。
  - 同一帧若 `DrawCmdCount == 0` 且 `clearTransparent == true`，仅录制清屏 Pass，不引入额外上传。

### D2. 统一 `UiDrawData` 缓冲与跨后端（Vulkan + D3D12）索引策略
- 单一 `Gfx.GPUBuffer unifiedUniformBuffer`（容量按 2 的幂增长，初始至少 64 条 × 96B = 6 KB），配合复用的 `byte[] uniformScratch`：
  - 每帧仅打包当帧 `drawCount` 条 `UiDrawUniform` 到 `uniformScratch`，用内容哈希/长度比较跳过完全未变的上传（静态 UI 帧 0 上传字节；动态 UI 帧合并为 1 次 `ScheduleData`）。
- **着色器跨后端索引验证（Task 1.1 红态前置核对）**：
  - 首选在 `RuntimeUi.slang` 中使用 `uint startInstance : SV_StartInstanceLocation`（配 `DrawCall.DrawIndexed(indexCount, 1, 0, 0, drawIndex)`）索引 `uiParams.drawData[startInstance]`；
  - 若红态实测发现 Slang 在 DXIL 与 SPIR-V 之间对 `SV_StartInstanceLocation` 语义存在后端差异（例如 D3D12 根常量需求或语义偏移），则立即降级为**100% 后端无关的 4 字节每实例顶点流**（`VertexInputFormat.eR32_UInt` + `firstInstance = drawIndex` 或静态顺序索引表缓冲），保证 Vulkan 与 D3D12 像素 100% 一致且零驱动/编译器假设！

### D3. 按 `textureId` 缓存 `ShaderStruct` 与同纹理 `DrawCallBatch` 合批
- 维护 `Dictionary<uint, Gfx.ShaderStruct> cachedTextureStructs`（`0` 代表 `whiteTexture`）：
  - 当某个 `textureId` 首次使用时创建一次 `ShaderStruct`，绑定 `drawData = unifiedUniformBuffer`、`uiTex = tex`、`uiSamp = UiSampler`；
  - 当纹理释放时同步 `Dispose()` 并移出缓存；当 `unifiedUniformBuffer` 因扩容重建时清空 `cachedTextureStructs`（低频事件，稳态为 0）。
- 录制 `RenderPass` 时遍历 `nativeFrame.DrawCmds`：
  - 若当前命令与上一条命令使用相同的有效 `textureId`，直接追加 `DrawCall`（含各自独立的 `VertexBuffer`/`IndexBuffer`/`ViewPort`/`Scissor`/`DrawIndexed`）到当前 `DrawCallBatch`；
  - 仅在 `textureId` 切换时开启新的 `DrawCallBatch`！
  - 结果：典型 HUD/面板（1 张白图 + 1 张字体图集 + 1–2 张图标）即使有 200 条 DrawCall，也只需极少数 `DrawCallBatch` 与 **0 次稳态每帧 `CreateShaderStruct`**。

### D4. 反射缓存、精确切片上传与诚实可观测指标
- **规避每帧 `frame.Device` 包装对象新建陷阱**：由于 `ProjectRendering` 每帧经 `backend.Borrow(CheckDevice)` 创建新的托管包装对象，`RuntimeHelpers.GetHashCode(frame.Device)` 会逐帧失效。因此将 `structTypeName` 反射缓存直接绑定到 `RuntimeUiGpuRenderer` 实例的 `cachedShaderPath`（并在 `shaderPath` 变更、资源重置或 `Dispose()` 时失效，绝不触碰内部原生指针）。
- 直接使用生成绑定已提供的 `GPUGraph.ScheduleData(..., ReadOnlySpan<byte>)` 精确切片重载，配合实例复用的 `byte[] uniformScratch` / `uploadScratch`（仅在需要扩容时重新分配），避免每帧碎片化托管数组分配。
- 基于真实执行路径计数暴露只读统计属性：`LastDrawCallCount`、`LastBatchCount`、`LastExtraUploadSubmissions`（按真实同步提交计数，禁止写死常量 0）、`LastShaderStructAllocations`（记录每帧实际调用 `CreateShaderStruct` 次数，稳态为 `0`）。报告收益时如实区分“减少 `DrawCallBatch` 批次数、托管 `CreateShaderStruct` 次数与额外同步提交”与底层 `GraphRecord.SetParam` 内部 `shader.Snapshot()` 克隆开销，不夸大为 GPU Draw 调用数减少。

## Risks / Trade-offs

- **`frame.Graph` 同帧上传与外部 `RenderToTarget` 目标兼容性**：`frame.Graph` 已经承担该帧全部渲染 Pass，提前在其上排入 `ScheduleData` 与 `Finalize` 完全符合引擎既有 `GPUGraph` 依赖推导模型（已在 `TestGraphTransfers` / `TestDeferredGraphTransfers` 双后端验证）；若 `frame.Device` 上 `GPUGraph` 报错，错误自然汇入帧主提交诊断。
- **动态扩容 `unifiedUniformBuffer` 时的 `ShaderStruct` 刷新**：扩容后必须重建 `cachedTextureStructs` 让所有缓存 `ShaderStruct` 指向新 `GPUBuffer`，旧缓冲由 `GPUBuffer` 内部 `shared_ptr` 保活至在途图结束。
