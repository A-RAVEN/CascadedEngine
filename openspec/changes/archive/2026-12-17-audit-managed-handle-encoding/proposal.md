## Why

R2 消除了调用方的载荷副本，但名为 upload 的缓冲区仍有每次 32 字节的托管分配。直接绑定对资源名使用 UTF-8 数组，需用实际调用确认贡献，并厘清长度、内容及所有权边界。

## What Changes

- US1 对比预建缓冲与图像句柄的图录制开销与单独编码，分离外部对象、ASCII、多字节和长名。
- US2 原生侧核验名称字节、类型与资源有效性，给出后续优化的范围和验收条件。

## Non-goals

不修改正式生成器、用户接口、ABI 或后端资源路径，不以分配量推断帧耗时。

## Capabilities

### New Capabilities

- `managed-handle-encoding` — 核对 C# 直接绑定在 GPUGraph 上传时为句柄名称分配的内存。

### Modified Capabilities

无。

## Impact

R3a 计划在香港时间 07:15 前完成。涉及托管 GraphBuilderProbe、TestGeneratedGraph 和双后端验证脚本。
