## Why

移除试验后，普通 Vulkan ExecuteGraph 仍等待整图完成，D3D12 普通路径复用单个上下文。现有延迟回收入口的测试无法证明普通调用能连续提交共享资源的图。

## What Changes

- US1 **BREAKING** 普通 ExecuteGraph 的调用签名不变。支持延迟回收且安全接管资源的后端允许提交后返回，返回本身不再承诺 GPU 已完成。同步兼容路径、显式 WaitIdle 和计时接口保留。
- US2 按一次 GPUGraph 执行取得一个 FrameContext。优先使用可安全复用的上下文，容量耗尽才为复用等待，不按窗口或 Tick 划分配额。
- US3 先排查依赖旧完成时机的原生与生成绑定调用，迁移必要的 CPU 观察边界，再用普通入口验证跨图读写、回收、失败与兼容行为。

## Non-goals

不改变项目管线的资源组织与宿主显式等待策略，不增加 C# 专用桥、公开围栏参数、视口帧号或呈现节流。设备能力不足、资源无法保活或契约未迁移时保留安全路径。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-execution` — 限定普通入口承诺，区分提交完成与 GPU 完成。
- `vulkan-frame-manager` — 按图执行取得可用上下文，允许普通入口安全延迟回收。
- `batch-vulkan-graphics-submissions` — 保持纯图形一次提交，区分同步等待与延迟回收。

## Impact

依赖 H4、H5。涉及 RenderInterface、VulkanRenderBackendNew、D3D12RenderBackend、原生调用者、生成绑定回归、GPUBackendTester 和提交统计工具。变更前须核对依赖旧同步语义的调用，单独评审和回滚。
