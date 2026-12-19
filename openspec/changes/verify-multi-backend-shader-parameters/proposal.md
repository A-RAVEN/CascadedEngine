## Why

单独运行两次测试程序无法暴露默认模块实例、同名库、全局缓存与跨后端资源串用的问题。

## What Changes

- 由同一宿主按名称同时使用两个 CRenderBackend，通过同一套生成类型和相同 CPU 数据按 160 和 140 字节两种步长独立绘制并读回前两条记录。
- 迁移 Mesh3D 上传与绑定，验证热重载、错绑隔离、旧按名路径与两语言使用文档。

## Capabilities

### New Capabilities

- `multi-backend-shader-parameters` — 验证同进程双后端与样例迁移。

### Modified Capabilities

无。

## Impact

S13 · 验证同进程双后端与样例迁移。依赖 S8.5、S9、S10、S11、S12。涉及模块管理调用点、GPUBackendTester、Mesh3D、托管绑定、网页手册和现有离线测试。

## Non-goals

不增加全局后端或新 Device 接口，不引入跨 API 资源共享或自动跨后端复制。
