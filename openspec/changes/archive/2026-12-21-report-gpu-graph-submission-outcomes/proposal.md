## Why

MAT-07B。两后端都能拒绝错误的上传图，但 Mesh3D 从无返回值的调用恢复后仍会更新缓存，导致画面停留在旧值。H6 已支持普通资源跨图依赖，样例仍在每次有写入时排空设备。

## What Changes

- 保留现有 ExecuteGraph，新增能经 CodeGen 投影的单次执行结果，覆盖录制失败、拒绝、部分提交与设备丢失。
- 让 Vulkan 必需上传无法录制时报告失败，核对 D3D12 对应错误路径。
- Mesh3D 只在全部写入被接受后发布缓存，安全拒绝后重试。移除样例独立上传后的 WaitIdle。

## Non-goals

不更改 H6 的普通入口签名，不开放队列、围栏或后端私有状态。不删除读回、呈现、尺寸切换、关停及既有同步测试的等待。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-graph-execution` 为普通图提供可查询的单次结果并报告录制遗漏。
- `csharp-rendering` 为结果入口生成公开托管调用，明确异步保活规则。
- `mesh3d-shader-bindings` 约束上传缓存、失败重试和跨图绘制。

## Impact

涉及 RenderInterface、VulkanRenderBackendNew、D3D12RenderBackend、绑定生成与 Mesh3D。依赖 A 的关停保护，保持老调用源兼容，更新绑定审计和签名指纹。
