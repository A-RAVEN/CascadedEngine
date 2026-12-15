## Why

H1 的等待试验和 H3 的双帧试验把实验分支留在了宿主、测试器与 Vulkan 初始化中。跨图资源同步应当在没有视口、脚本宿主、逻辑帧和纹理轮换的情况下成立。

## What Changes

- US1 移除视口逻辑帧、自动双份输出及配套绑定、读者票据和专用原生提交桥，恢复现有单输出与生成绑定路径。解除 Vulkan 上下文数量对视口试验的依赖。
- US2 保留回调返回即撤权、宿主独占提交、错误背景、D3D12 尺寸修复、按图像管理呈现信号及受支持的 Vulkan 呈现围栏。
- US3 **BREAKING** 停止支持 H1/H3 在线试验开关、试验导出和专属采集入口，保留历史结果、离线复算和可独立运行的安全测试。

## Non-goals

不改变普通 ExecuteGraph 的返回时机，不移除既有单张中间纹理，不设计资源池、缓冲策略、限帧或呈现节流。H0 结果与 H2 的内部异步提交继续可用。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `project-render-pipelines` — 退役两轮视口试验的在线要求，明确宿主与跨图同步的边界。

## Impact

涉及 Scripting.Managed、CSharpHost、两后端的试验探针、GPUBackendTester、离线工具与网页说明。工程的 IViewportPipeline、GPUGraph 和生成 ABI 保持不变。先独立验证本项，再实施 H5。
