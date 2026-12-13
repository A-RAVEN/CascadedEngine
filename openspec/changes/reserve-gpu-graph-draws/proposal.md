## Why

原生批次追加 Draw 时会多次扩容。优化构建的独立实验中，预留一万条记录让无绑定和带顶点绑定的原生录制中位数分别下降 29.8% 和 38.3%。两种托管入口的实际收益仍需验证。

## What Changes

- 为原生批次和两种解码路径提供有界的容量预留，保持现有调用可用。
- 将容量对照及带绑定负载纳入可复跑的优化构建基准。

## Non-goals

更改复制契约、要求工程提前知道绘制数、改变已有载荷布局。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-execution` — 批次容量提示、异常输入与等价录制。

## Impact

E1 · P0，在 E0 绑定容器评估后重新采集基线，单独测量容量预留收益。涉及 RenderInterface、CodeGen、CSharpHost 和 GPUBackendTester。
