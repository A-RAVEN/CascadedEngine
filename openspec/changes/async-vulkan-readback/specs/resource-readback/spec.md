## MODIFIED Requirements

### Requirement: 后端各自实现搬运与同步
Vulkan 与 D3D12 后端 SHALL 各自实现"图像/buffer → 载体"的搬运与同步，接口层语义一致。

#### Scenario: Vulkan 异步实现（外部图像与设备局部缓冲）
- **WHEN** 使用 Vulkan 后端对外部图像或 device-local 外部缓冲调用 `Readback`
- **THEN** 系统通过 GPU 侧时间线信号量（或兼容围栏）衔接源资源先序依赖（不在 `Readback` 内调用全设备 CPU 排空），经 `vkCmdCopyImageToBuffer`（前置布局 barrier 到 `TRANSFER_SRC_OPTIMAL` 并恢复布局）或 `vkCmdCopyBuffer` 搬运至 host staging、发布完成点后立即返回 pending token；仅在 `token.Wait()` 时阻塞等待完成、失效主机缓存、拷入 `dst` 并释放暂存与命令缓冲

#### Scenario: Vulkan 同步快速路径（host-visible 缓冲）
- **WHEN** 使用 Vulkan 后端对无在途 GPU 写者依赖的 host-visible 外部缓冲调用 `Readback`
- **THEN** 系统直接 `Map` 写 `dst` 并返回已就绪 token（`IsReady() == true`）

#### Scenario: D3D12 异步实现（外部图像与非直读缓冲）
- **WHEN** 使用 D3D12 后端对外部图像或非 CPU 直可读外部缓冲调用 `Readback`
- **THEN** 系统通过 GPU 侧队列等待衔接源资源先序依赖（不在 `Readback` 内调用全设备 CPU `WaitIdle`），经 `CopyTextureRegion`/`CopyBufferRegion` 写入 READBACK heap（dst rowPitch 256 / placement 512 对齐）并发出单调围栏信号后立即返回 pending token，且将本次回读的完成点发布回源资源同步状态；仅在 `token.Wait()` 时阻塞等待围栏、将字节拷入 `dst` 并释放暂存资源

#### Scenario: D3D12 同步快速路径（CPU 直可读缓冲）
- **WHEN** 使用 D3D12 后端对无在途 GPU 写者依赖的 `UPLOAD`/`READBACK` 堆外部缓冲调用 `Readback`
- **THEN** 系统可直接 `Map` 拷入 `dst` 并返回已就绪 token（`IsReady() == true`）

## ADDED Requirements

### Requirement: Vulkan 异步读回令牌与 D3D12 语义对称

Vulkan 异步 `IReadbackToken` MUST 与 D3D12 异步令牌保持一致的状态查询、跨图覆写保护、源资源保活与安全释放契约，且在 Vulkan 验证层下零错误。

#### Scenario: 队列受阻时立即返回 pending 且放行后读回精确字节
- **WHEN** 在 Vulkan 后端阻塞图形队列后发起外部图像或设备局部缓冲 `Readback`（`dst` 预填哨兵）
- **THEN** `Readback` 立即返回非空 token，此时 `token->IsReady()` 为 `false` 且 `dst` 保持原哨兵；放行队列后 `IsReady()` 转真，`token->Wait()` 写入与 D3D12 逐字节一致的结果

#### Scenario: 源资源提前释放、在途覆写保护与提前 Reset / 关闭排空
- **WHEN** 调用方在 `Wait()` 前释放源 `GPUTexture`/`GPUBuffer` 引用、向同一源资源提交覆写图、直接调用 `Reset()`/销毁 token，或在令牌未完成时调用 `RenderBackend_Vulkan::Release()`
- **THEN** 源资源保活且覆写图受完成点排序约束、不污染旧版读回结果；未等待释放与后端关闭均按序回收命令缓冲与 VMA 暂存，Debug 验证层零 VUID、零 VMA 泄漏
