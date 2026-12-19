## Why

两个批次可引用同一个可变参数对象。延迟执行时后一次修改可能改变前一批次的参数及资源依赖。

## What Changes

- 在原生和托管 SetParam 成功时固定该次参数，并覆盖字典分派与直接填表，保持现有覆盖顺序、作用域和图资源跟踪。
- 让快照跟随图提交完成、丢弃与失败路径释放，隔离库重载。

## Capabilities

### New Capabilities

- `graph-parameter-snapshots` — 固定 GPUGraph 录制时的参数值和资源引用。

### Modified Capabilities

- `gpu-graph-execution` — 明确参数冻结点、追加和重复执行的寿命。
- `generated-graph-builders` — 托管调用时捕获参数，保留资源失效、借用和失败回滚检查。

## Impact

S9 · 固定 GPUGraph 录制时的参数值和资源引用。依赖 S7、S8、S8.5。涉及 RenderInterface、GPUGraph、C++ 与托管绑定、两端执行器和完成点管理。

## Non-goals

不定义逻辑帧，不增加全局等待，不复制外部纹理或缓冲的 GPU 内容。
