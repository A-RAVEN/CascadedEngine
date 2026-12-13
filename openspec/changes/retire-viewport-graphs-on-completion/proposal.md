## Why

宿主逐帧等待全部 GPU 工作完成，影响 CPU 与 GPU 重叠。借用图、输出、预览合成和交换链具有不同的最后使用时刻，直接移除等待可能提前释放资源。

## What Changes

- 以最后一次使用的完成信号维护有界在途帧，按依赖等待、复用和释放。
- 在两个后端验证窗口呈现、预览隔离、尺寸变化、脚本代际退出及同步回退。

## Non-goals

无条件移除 WaitIdle、默认增加输入延迟、改变旧版显式提交规则。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `project-render-pipelines` — 视口在途帧的完成、资源回收与回退。

## Impact

H · 后续，依赖 G 的测量和完成语义核对。涉及 RenderInterface、两个后端、Scripting.Managed 与编辑器合成。
