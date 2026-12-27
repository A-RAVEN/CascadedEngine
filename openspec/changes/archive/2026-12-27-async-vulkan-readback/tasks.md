## 1. 红态基线与现状核查

- [x] 1.1 [P] [US1] 在改动前的 Vulkan 后端运行双后端异步回读回归用例（队列门控阻塞下验证 `Readback()` 立即返回且 `!token->IsReady()`、`dst` 保持哨兵），记录 Vulkan 当前在 `Readback()` 内同步阻塞的真实变红基线。
- [x] 1.2 [P] [US1] 核实 `RenderBackend_Vulkan.cpp` 中 `SubmitToTimeline`、`WaitGraphPoints`、`VulkanCommandListManager` 命令池同步及 `RenderBackend_Vulkan::Release()` 销毁顺序约束。

## 2. Vulkan 异步回读实现与生命周期加固

- [x] 2.1 [US1] 重构 `VulkanReadbackToken` 为共享状态 `VulkanAsyncReadbackState` 并接入 `RenderBackend_Vulkan` 在途追踪表：保活源 `GPUTexture`/`GPUBuffer`、命令缓冲与 VMA 暂存；实现非阻塞 `IsReady()`、幂等 `Wait()`（含 `dst.size()` 防御性校验、`vmaInvalidateAllocation` 主机缓存失效及完成后即刻在锁内归还命令缓冲与暂存）、幂等 `Reset()`/析构安全排空，以及 `RenderBackend_Vulkan::Release()` 关闭期统一回收。
- [x] 2.2 [US1] 改造 `RenderBackend_Vulkan::Readback(ImageHandle, dst)`（外部纹理）与 `Readback(BufferHandle, dst)`（device-local 外部缓冲）为真异步提交：移除入口全设备排空 `PrepareImmediateAccess` 与末尾 `token->Wait()`，在时间线路径经 `SubmitToTimeline` 衔接源资源 GPU 依赖并发布完成点（外部缓冲只读发布，外部纹理布局转换按冲突发布）；保留 `!m_TimelineSupported` 围栏回退路径、host-visible 直读快速路径与窗口 `Backbuffer` 呈现前捕获路径不变。

## 3. 双后端验证、文档同步与编译验证

- [x] 3.1 [US1] 在 Debug（Vulkan 验证层开启）与 RelWithDebInfo 普通构建下运行双后端异步回读用例、`TestReadback`、`TestBackbufferReadback`、`python -B Tools/check_backbuffer_readback.py`、`python Tools/run_gpu_regression.py`、`Tools/check_interface_encapsulation.py` 与 `CoreTests`，确认双后端异步回读语义对称、像素逐字节一致、Vulkan `validation.log = 0 B`、零 VMA 泄漏。
- [x] 3.2 [US1] 在探针构建（`python build.py --with-probes`）下复跑 `Tools/check_gpu_sync.py` 与 `Tools/check_gpu_queue_dependencies.py`，确认跨图同步与回归无回退，随后恢复普通构建（`CA_SHADER_LIFETIME_PROBES=OFF`）。
- [x] 3.3 [US1] 同步更新 `openspec/specs/resource-readback/spec.md`、`docs/ROADMAP.md` 与 `docs/testing.md`，记录双后端异步回读验收证据。
- [x] 3.4 [US1] 编译验证与修复：恢复普通配置并运行 `build.bat`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
