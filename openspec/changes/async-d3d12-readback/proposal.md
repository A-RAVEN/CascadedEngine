## Why

`CRenderBackend::Readback(ImageHandle/BufferHandle, dst)` 与 `IReadbackToken` 的公开契约明确要求「异步声明 + 显式同步」：`Readback()` 提交 GPU 拷贝并返回令牌，`IsReady()` 提供真实非阻塞完成查询，`Wait()` 作为唯一同步点与 CPU 拷贝落盘时机。但当前 `D3D12RenderBackend` 的外部图像与外部缓冲回读仍是全同步实现：在 `Readback()` 内直接触发 `m_GPUFrameManager.WaitIdle()` 全设备 CPU 排空、提交拷贝、阻塞等围栏并把字节拷入 `dst`，返回的 `D3D12ReadbackToken` 其 `Wait()`/`IsReady()`/`Reset()` 几乎是空转（2026-08-28 当时因 `D3D12ReadbackToken::Release()` 对 `ComPtr` 误调 `->Release()` 后再赋 `nullptr` 造成双重释放 `ACCESS_VIOLATION`，临时回退为同步）。这导致两后端语义与生命周期不对称，且是图形后端目前最后一项明确的遗留契约技术债。

## What Changes

- **D3D12 外部图像与外部缓冲回读改为真异步提交**：
  - `RenderBackend_D3D12::Readback(ImageHandle, dst)`（外部纹理）与 `Readback(BufferHandle, dst)`（非 CPU 直可读外部缓冲）仅录制并提交回读命令、挂接源资源队列 GPU 侧依赖等待（`QueueWait`，不再在 `Readback()` 内调用 `m_GPUFrameManager.WaitIdle()` 做全设备 CPU 阻塞排空），并发出单调围栏信号后立即返回 pending `D3D12ReadbackToken`。
  - 在源资源的 `GPUResourceAccess` 上按只读使用发布本次回读对应的完成点（`Publish(false, completionSet)`），保证后续图若写入或覆写同一源资源时自动按 GPU 围栏排队等待回读完成，而并发只读不产生多余等待。
  - 修复 `D3D12ReadbackToken` 生命周期：改用显式共享状态与正确的 `ComPtr::Reset()` 释放顺序（命令列表先于分配器，且必等围栏完成或移交故障隔离后再释 READBACK 分配），保留源 `GPUTexture`/`GPUBuffer` 强引用直至完成，支持 `IsReady()` 真实非阻塞轮询、`Wait()` 幂等阻塞并把数据拷入 `dst`（含写入前 `dst.size()` 防御性校验）、`Reset()`/析构安全排空回收；在 `RenderBackend_D3D12::Release()` 时排空并回收所有在途回读状态，杜绝 D3D12MA 泄漏断言或悬垂 COM。
  - 保留 CPU 可直读堆（`UPLOAD`/`READBACK`）的快速直接 `Map` 路径（立即可用）、窗口 `Backbuffer` 呈现前登记捕获路径，以及既有 `readback-signal` / `readback-wait` 故障隔离与 `m_BufferPool->Seal()` 语义（在 `readback-wait` 中由 `token->Wait()` 触发隔离并保持 `dst` 不变、`IsReady()==false`）。
- **新增 D3D12 异步回读专项测试与队列门控红绿验收**：
  - 在 `Test/GPUBackendTester` 补充异步回读用例，覆盖：`Readback()` 在门控队列阻塞下立即返回且 `!token->IsReady()`、`dst` 未被提前改写；放行后 `IsReady()` 转真且 `Wait()` 写入精确像素/字节；提交后立即释放调用方 `shared_ptr` 源资源仍安全完成；回读在途时后续图覆写同一资源仍读回旧版数据（验证 `Publish(false, ...)` 写后读保护）；未 `Wait()` 直接 `Reset()`/析构及后端提前 `Release()` 零崩溃、零 D3D12 Debug Layer 报错、零 D3D12MA 泄漏。
- **更新文档与欠账**：同步主规范 `openspec/specs/resource-readback/spec.md`、`docs/ROADMAP.md`、`docs/testing.md` 并清理 `docs/backlog.md` 中 2026-08-28 的 D3D12 异步回读欠账。

## Non-goals

- 不改动 `CRenderBackend::Readback` 或 `IReadbackToken` 的 C++ 公开函数签名或 C# 绑定产物（零 ABI 改动）。
- 不实现零拷贝读回缓冲抽象，不扩展多 mip / 多 layer / MSAA / 3D / 压缩或深度-模板 multi-aspect 图像读回支持范围。
- 不改动窗口 `Backbuffer` 呈现前登记式捕获契约（`D3D12BackbufferReadbackToken` 保持原语义）。
- 不在本 change 中改造 Vulkan 端 `Readback`（Vulkan 另按需评估，本 change 保持 Vulkan 全部既有回读行为与双后端读回像素逐字节一致）。
- 不引入超出读回本身所需的持久化读回池策略调优（命令分配器/列表复用以轻量有界复用为准，避免过度设计）。

## Capabilities

### New Capabilities
（无）

### Modified Capabilities
- `resource-readback`: 明确 D3D12 外部图像与非直读外部缓冲的异步令牌契约（非阻塞 `IsReady()`、延迟到 `Wait()` 的同步与写入、源资源在途保活与跨图只读发布、未等待即释放与后端先析构的安全排空，以及 `Wait()` 阶段故障隔离语义）。

## Impact

- `D3D12RenderBackend/private/RenderBackend_D3D12.h`、`D3D12RenderBackend/private/RenderBackend_D3D12.cpp`
- `D3D12RenderBackend/private/ResourceManagment/FrameBoundResourceManager.h`、`FrameBoundResourceManager.cpp`（如需对外暴露单队列回读信号/等待辅助接口）
- `Test/GPUBackendTester/`（`Main.cpp`、`PooledBuffersTest.inc` 及新增异步回读测试段）、`Tools/check_d3d12_buffer_pool.py`
- `openspec/specs/resource-readback/spec.md`、`docs/ROADMAP.md`、`docs/backlog.md`、`docs/testing.md`
