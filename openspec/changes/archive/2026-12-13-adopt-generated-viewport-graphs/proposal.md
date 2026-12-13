## Why

现有视口把清屏、三角形和提交策略揉在一起，工程难以控制同一 Pass 中的多次绘制。直接开放图和颜色目标后，还需要保证工程无法跨视口复用借用资源，并且在回调失败时能丢弃尚未提交的帧。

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

## 审查修订

旧登记和新登记共享用途唯一性，工程显式选择 RegisterGraph 后才能使用借用图。保留 Register 及独立的旧版夹具，避免把新规则强加给既有工程。C 的测量显示大批量生成回放仍有额外分配，因此本次只迁移三个示例，不替换所有字段路径。
