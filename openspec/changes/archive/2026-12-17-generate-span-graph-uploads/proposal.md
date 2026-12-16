## Why

RenderGallery 和项目参数示例都需要把 MemoryMarshal.AsBytes 的结果先转为临时 byte[]，随后原生图会再复制一遍。原生声明已经包含长度和必须复制的标记，足以在保持现有 ABI 的同时减少一次托管分配。

## What Changes

- US1 对已声明同步复制的字节窗生成接收 ReadOnlySpan<byte> 的独立调用形状，保留原有数组重载、访问检查、偏移与错误语义。
- US2 用实际图像和缓冲验证栈内存、切片、改写后执行、非法输入与跨后端绘制，再比较分配量并更新示例。

## Non-goals

不引入借用到调用结束之后的指针、异步零拷贝、手写 GPU 特例或额外原生 ABI 槽位。

## Capabilities

### New Capabilities

- `managed-graph-span-upload` — 用 CodeGen 从强制复制的原生上传契约生成只读字节跨度入口。

### Modified Capabilities

无。

## Impact

R2 计划在香港时间 07:46 前完成。涉及CodeGen、托管签名和图形探针、RenderGallery 与独立手册。
