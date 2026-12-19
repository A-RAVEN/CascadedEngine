## Why

LayoutProbe 同一份逻辑数据在两端分别占 160 和 140 字节。旧规则会拒绝合法的物理差异，导致用户无法共享同一份 CPU 数据。

## What Changes

- 每个已启用的语言出口为每个逻辑类型生成普通 CPU 值类型，按实际物理布局复用或生成专用写入函数。
- 以资源声明创建强类型缓冲，并由目标缓冲决定 ScheduleData 的实际写入方式。禁止生成记录意外回退到按 sizeof 复制的旧重载。

## Capabilities

### New Capabilities

- `shader-buffer-writers` — 按物理布局生成数据写入函数。

### Modified Capabilities

- `managed-shader-generation` — 允许物理布局差异，继续拒绝逻辑冲突与伪造元数据。
- `project-shader-generation` — 按逻辑契约跨目标匹配，保护 C++ 与 C# 联合发布。

## Impact

S11 · 按物理布局生成数据写入函数。依赖 S6、S10。涉及 Tools/CodeGen、项目生成器、CRenderBackend、GPUBuffer、GPUGraph 上传及托管桥。

## Non-goals

不强推 Vulkan 的 DX 或标量布局，不在用户代码中暴露偏移，不在数据写入函数里绑定描述符。
