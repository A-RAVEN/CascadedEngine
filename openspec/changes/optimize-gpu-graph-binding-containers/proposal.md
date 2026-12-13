## Why

DrawCallBatch 按名称保存参数和顶点流布局，每条 DrawCall 还单独保存顶点缓冲。小表的构造、分配与复制可能比查找更贵，现有容量预留实验无法说明各表的独立成本。

## What Changes

- E0 · P0，逐表测量空表、少量绑定与大量绑定成本，优先改善每条绘制重复承担的成本。
- 对有实测收益的路径采用紧凑存储，保持同名覆盖、追加快照、资源寿命与双后端绑定结果。
- 给 E1 留下可复跑的容器基线。

## Non-goals

不调整 Draw 数组容量、追加所有权、绑定槽位和 Shader 反射。不生成新的 C# 参数类型，不替换全引擎容器。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-execution`：约束图形批次与单次绘制的按名绑定在存储变化时保持一致。

## Impact

涉及 RenderInterface 的 GPUGraph、CodeGen 字段编解码、CSharpHost 基准和 Vulkan、D3D12 读取端。保留现有 C++ 和生成 C# 调用契约。
