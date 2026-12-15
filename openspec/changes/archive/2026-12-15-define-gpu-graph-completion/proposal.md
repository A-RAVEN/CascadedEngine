## Why

Vulkan 的帧管理规范要求提交后立即返回，合并提交规范要求等图完成。D3D12 还可能在图返回后才完成。宿主目前只看到 void，无法可靠区分空图、失败和已完成的图。

## What Changes

- US1 为 RenderInterface 增加内部提交结果，区分提交进度、执行完成、呈现与回收。保留普通 ExecuteGraph 入口及当前两后端的等待行为。
- US2 统一 Vulkan 默认路径的完成要求，增加能暂停队列、拒绝提交及模拟信号失败的测试夹具。

## Non-goals

不关闭 WaitIdle，不启用异步，不改变工程 C# 回调、旧适配器或图内调度。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-execution` — 定义一次调用能证明的工作和失败边界。
- `vulkan-frame-manager` — 以实际提交记录判定上下文何时可用，明确默认调用和可选异步调用的区别。

## Impact

H0 首先执行。涉及 RenderInterface、VulkanRenderBackendNew、D3D12RenderBackend 与 GPUBackendTester，为 H1 的资格检查和 H2 的队列完成点提供依据。
