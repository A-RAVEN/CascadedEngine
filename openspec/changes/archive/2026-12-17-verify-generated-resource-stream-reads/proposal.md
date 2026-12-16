## Why

现有 TResource 测试用立即拷贝的内存替身，文件实现却在 SubmitAndWait 才填充。容器读取时，生成代码会根据刚读取的长度选择如何继续，需要先用真实变长类型验证，再确定文件句柄应复用到哪里。

## What Changes

- US1 使用真实生成器、真实文件模块与带可变长度的合法资源，复核读写顺序和磁盘往返。
- US2 若确认风险，为单次解码提供立即可读的来源，核对失败、偏移、重复读和文件替换，同时保留普通文件批延迟语义。

## Non-goals

不缓存跨提交文件句柄，不改变资源格式或着色器库版本，不扩大到场景 UUID 与资产登记。

## Capabilities

### New Capabilities

- `generated-resource-stream-reads` — 让生成的资源读者在消费长度及字段之前拿到实际字节，验证文件读取的复用边界。

### Modified Capabilities

无。

## Impact

I4 计划在香港时间 07:51 前完成。涉及IOManager 批接口、IOManager_FS、TResource、CodeGen 测试、网页和路线图。
