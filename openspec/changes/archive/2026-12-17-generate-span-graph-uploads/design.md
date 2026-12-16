## Context

RenderGallery 和项目参数示例都需要把 MemoryMarshal.AsBytes 的结果先转为临时 byte[]，随后原生图会再复制一遍。原生声明已经包含长度和必须复制的标记，足以在保持现有 ABI 的同时减少一次托管分配。

## Goals / Non-Goals

用 CodeGen 从强制复制的原生上传契约生成只读字节跨度入口。不引入借用到调用结束之后的指针、异步零拷贝、手写 GPU 特例或额外原生 ABI 槽位。

## Decisions

### 执行前审查修订（2026-12-17）

审查确认方法模型已有 requiredCopyParam 与 windowLengthByPointer，绑定层会固定入参，图在 AddData 中 memcpy。固定新形状为三参，保留 offset 的 ulong，去掉 bool 开关以免与原来的四参 null、default、数组或方法组冲突。仅投影单个字节窗，普通 UploadWindow 夹具不应生成。零字节上传在图中可能没有可读取的存储，新接口拒绝空跨度，旧数组行为不变。用 TestGeneratedGraph 独立的非执行图检查图像和缓冲的 64 位目的偏移、指针、长度、记录数及复制内容，使用 RenderGallery 另验真实 GPU 执行。发起线程按相同输入预热后交替测量，单独报告辅助分配。

只对带 CA_BIND_REQUIRE_COPY 且有一对字节指针和长度的正向调用生成新形状。保留四参数组接口，新增三参 ScheduleData(handle, ReadOnlySpan<byte>, offset)。新签名省略复制开关，底层恒为真。既有窗口和其他 byte[] 形状保持原状。生成的调用在 fixed 内走原指针和长度槽位，交给图同步复制。共用图访问检查、失效判定、错误处理和自返回语义。
对原代码生成器夹具及真实绑定检查签名、来源和 ABI。用夹具运行时核对数组与跨度的区别，用真实图核对图像和缓冲复制后的内容与偏移。比较同图相同字节数的发起线程分配，不把省下的临时数组视为 GPU 提速。

## Risks / Trade-offs

四参与三参分开避免改变原调用的重载选择。空跨度容易导致零长度资源拷贝，三参接口显式拒绝；保持旧数组契约。只在原生层保证强制复制时允许直接传栈数据，固定仅覆盖当前同步调用。
