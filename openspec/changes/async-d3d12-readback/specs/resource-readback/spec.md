## MODIFIED Requirements

### Requirement: 后端各自实现搬运与同步
Vulkan 与 D3D12 后端 SHALL 各自实现"图像/buffer → 载体"的搬运与同步，接口层语义一致。

#### Scenario: Vulkan 实现
- **WHEN** 使用 Vulkan 后端回读图像
- **THEN** 系统经 `vkCmdCopyImageToBuffer` 搬运，前置布局 barrier 到 `TRANSFER_SRC_OPTIMAL`（源 scope = COLOR_ATTACHMENT_OUTPUT + COLOR_ATTACHMENT_WRITE），并以 fence 同步

#### Scenario: Vulkan 实现（buffer）
- **WHEN** 使用 Vulkan 后端回读 device-local buffer
- **THEN** 系统经 `vkCmdCopyBuffer` 到 host staging 并 fence 同步；host-visible buffer 直 map 写 `dst`

#### Scenario: D3D12 异步实现（外部图像与非直读缓冲）
- **WHEN** 使用 D3D12 后端对外部图像或非 CPU 直可读外部缓冲调用 `Readback`
- **THEN** 系统通过 GPU 侧队列等待衔接源资源先序依赖（不在 `Readback` 内调用全设备 CPU `WaitIdle`），经 `CopyTextureRegion`/`CopyBufferRegion` 写入 READBACK heap（dst rowPitch 256 / placement 512 对齐）并发出单调围栏信号后立即返回 pending token，且将本次回读的完成点发布回源资源同步状态；仅在 `token.Wait()` 时阻塞等待围栏、将字节拷入 `dst` 并释放暂存资源

#### Scenario: D3D12 同步快速路径（CPU 直可读缓冲）
- **WHEN** 使用 D3D12 后端对无在途 GPU 写者依赖的 `UPLOAD`/`READBACK` 堆外部缓冲调用 `Readback`
- **THEN** 系统可直接 `Map` 拷入 `dst` 并返回已就绪 token（`IsReady() == true`）

### Requirement: 调用者保持 dst 存活直至 Wait + 后端在写入 dst 前校验

调用者 SHALL 保持 `dst` 指代的底层内存存活、且其大小不缩水，直到 `token.Wait()` 返回（含 `Wait` 前不得 resize/释放承载 `dst` 的容器）。后端 SHALL 在**把数据写入 `dst` 前**（包括 Vulkan 与 D3D12 异步路径的 `Wait()` 内 `memcpy` 前，以及直读快速路径的 `Readback()` 内）记录读回所需字节数并校验 `dst.size()` 不小于该值，不足则**报错而非越界写**。

#### Scenario: 调用者遵守约定读取成功
- **WHEN** 调用者在一张离屏 RT 或外部缓冲 `Readback(resource, dst)` 返回 token 后、`Wait()` 返回前保持 `dst` 底层内存存活
- **THEN** `Wait()` 把像素或字节填入 `dst`，无越界写

#### Scenario: 后端在写入点防御性校验 dst 大小
- **WHEN** 后端在写入 `dst` 前（异步路径 `Wait()` 内 memcpy 前或直读路径 `Readback()` 内）发现 `dst.size()` 小于读回所需字节数
- **THEN** 系统打印错误、跳过写入（不越界写 `dst`）并使 `IsReady()` 保持为假

## ADDED Requirements

### Requirement: D3D12 异步读回令牌的真实状态查询、资源保活与安全释放

D3D12 异步 `IReadbackToken` MUST 反映真实 GPU 围栏完成状态，并在跨图覆写、调用方提前释放源资源、未等待即释放令牌、后端提前关闭以及等待失败时保持内存与同步安全。

#### Scenario: 队列受阻时立即返回 pending 且不提前改写 dst
- **WHEN** 借助队列门控阻塞目标队列后调用 D3D12 `Readback(image/buffer, dst)`（`dst` 预填哨兵字节）
- **THEN** `Readback` 不阻塞并立即返回非空 token，此时 `token->IsReady()` 为 `false` 且 `dst` 仍为原哨兵；打开队列门控后 `IsReady()` 转为 `true`，调用 `token->Wait()` 后 `dst` 写入与 GPU 渲染/计算结果一致的精确字节

#### Scenario: 回读在途时源资源可提前释放且后续图覆写不污染读回结果
- **WHEN** 调用方发起 D3D12 异步 `Readback` 后立即释放自身持有的源 `GPUTexture`/`GPUBuffer` 引用，或在 `token->Wait()` 之前向同一源资源提交覆写图
- **THEN** 源资源由在途回读令牌保活直至 GPU 拷贝完成，后续覆写图受已发布完成点排序约束，最终 `token->Wait()` 读回的仍是回读发起前的旧版数据，且释放后无 D3D12 Debug Layer 报错或 D3D12MA 泄漏

#### Scenario: 未 Wait 直接 Reset、析构令牌或后端提前关闭
- **WHEN** 调用方在未调用 `Wait()` 的情况下直接调用 `token->Reset()`、销毁 token，或在仍有在途 token 时调用 `CRenderBackend::Release()`
- **THEN** 系统按「等待 GPU 完成 → 释放命令列表 → 释放分配器 → 释放暂存分配 → 释放源引用」顺序安全回收全部资源，不写入未等待的 `dst`，无 COM 双重释放、无悬垂指针且无 D3D12MA 泄漏断言

#### Scenario: 信号或等待阶段故障隔离
- **WHEN** D3D12 缓冲回读在提交 `Signal` 阶段失败（`readback-signal`）或在 `token->Wait()` 等待围栏阶段失败（`readback-wait`）
- **THEN** `readback-signal` 返回空 token；`readback-wait` 由 `Wait()` 隔离未确认提交并保持 `IsReady() == false`；两者均保持 `dst` 原哨兵不被改写、封存共享缓冲池并保活源缓冲与暂存资源直至后端关闭排空
