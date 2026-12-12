## Why

现有视口把清屏、三角形和提交策略揉在一起，工程难以控制同一 Pass 中的多次绘制。

## What Changes

- 新增显式选择的宿主提交模式，提供当帧 Graph 和 Color，保留旧登记路径。
- 迁移 Clear、TwoPass2D、Mesh3D，验证预览、游戏、失败、重载与资源回收。

## Non-goals

默认提供 3D 渲染器、强制分配深度、删除仍有调用者的旧 API。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `project-render-pipelines` — 区分旧版显式提交与新版宿主提交，约束借用图和颜色目标。

## Impact

依赖 generate-gpu-graph-builders。涉及 Scripting.Managed、样例、编辑器与双后端测试，以及网页手册。
