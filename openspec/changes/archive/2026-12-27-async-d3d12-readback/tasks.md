## 1. 红态基线与现状核查

- [x] 1.1 [P] [US1] 在 `Test/GPUBackendTester` 编写 D3D12 异步回读回归用例（覆盖门控队列阻塞下 `Readback()` 立即返回且 `!token->IsReady()`、`dst` 保持原哨兵、放行后 `IsReady()` 转真且 `Wait()` 精确落盘、提交后提前释放源资源、回读在途时后续图覆写源资源仍读回旧版、未 `Wait()` 直接 `Reset()`/析构及后端提前 `Release()` 安全回收），在改动前的 D3D12 同步实现上运行并记录真实变红基线。
- [x] 1.2 [P] [US1] 核实 `D3D12RenderBackend/private/ResourceManagment/FrameBoundResourceManager.h/.cpp` 与 `RenderBackend_D3D12.h/.cpp` 中队列单调围栏、跨队列 `QueueWait`、`GPUResourceAccess::Publish`、`m_FailedBufferReadback` 及 `PooledBuffersTest.inc` / `Tools/check_d3d12_buffer_pool.py` 的 `readback-signal` / `readback-wait` 契约边界。

## 2. D3D12 异步读回实现与生命周期加固

- [x] 2.1 [US1] 在 `GPUFrameManager` 补齐单队列单调围栏发号辅助接口（供回读复用既有 Direct/Compute 围栏并生成 `GPUCompletionSet`），避免每次回读新建独立内核围栏且天然纳入 `WaitIdle()` 与 `GPUResourceAccess` 同步体系。
- [x] 2.2 [US1] 重构 `D3D12ReadbackToken` 与 `D3D12AsyncReadbackState`：彻底移除 `ComPtr` 裸 `->Release()` 双重释放缺陷，改用共享状态持有设备/围栏/命令列表/分配器/READBACK 暂存/源资源引用；实现真实非阻塞 `IsReady()`、幂等 `Wait()`（含写入前 `dst.size()` 防御性校验、正确 `SUCCEEDED(Map)` 判断与完成后即刻释放暂存）及幂等 `Reset()`/析构安全排空；在 `RenderBackend_D3D12::Release()` 中先排空并释放全部在途回读状态。
- [x] 2.3 [US1] 改造 `RenderBackend_D3D12::Readback(ImageHandle, dst)`（外部纹理）与 `Readback(BufferHandle, dst)`（非 CPU 直可读外部缓冲）为真异步提交：移除提交前的全设备 CPU `m_GPUFrameManager.WaitIdle()`，改用 GPU 侧 `QueueWait` 衔接先序依赖并发布回读完成点（外部缓冲按只读发布；外部纹理有布局转换时按冲突发布避免与并发 SRV 冲突）；保留 `UPLOAD`/`READBACK` 直读快速路径与窗口 `Backbuffer` 呈现前登记捕获路径不变。
- [x] 2.4 [US1] 保持并适配 `readback-signal`（提交阶段隔离返回 null）与 `readback-wait`（`token->Wait()` 阶段隔离、`IsReady()==false`、`dst` 保持原哨兵、封存缓冲池并保活至关闭排空）故障隔离逻辑，同步更新 `Test/GPUBackendTester/PooledBuffersTest.inc` 与 `Tools/check_d3d12_buffer_pool.py`。

## 3. 双模式验证、文档同步与编译验证

- [x] 3.1 [US1] 在 Debug（D3D12 Debug Layer 开启）与 RelWithDebInfo 普通构建下运行新增 D3D12 异步回读用例、`TestReadback`、`TestBackbufferReadback`、`python -B Tools/check_backbuffer_readback.py`、`python Tools/run_gpu_regression.py`（双后端 16/16）、`Tools/check_interface_encapsulation.py` 与 `CoreTests`，确认零 D3D12 Debug Layer 报错、零 D3D12MA 泄漏断言、双后端像素逐字节一致且绑定基线零改动。
- [x] 3.2 [US1] 在探针构建（`python build.py --with-probes`）下运行 `Tools/check_d3d12_buffer_pool.py`（含 `readback-signal` / `readback-wait`）与 `Tools/check_gpu_sync.py`，验证故障隔离与离线核验全通，随后恢复普通构建（`CA_SHADER_LIFETIME_PROBES=OFF`）。
- [x] 3.3 [US1] 同步更新 `openspec/specs/resource-readback/spec.md`、`docs/ROADMAP.md`、`docs/testing.md` 与 `docs/backlog.md`（移出 2026-08-28 D3D12 异步回读待办并记录验收证据）。
- [x] 3.4 [US1] 编译验证与修复：恢复普通配置并运行 `build.bat`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
