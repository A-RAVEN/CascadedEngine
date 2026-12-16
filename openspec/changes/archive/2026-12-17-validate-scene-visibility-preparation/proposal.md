## Why

T6c 的固定绘制仅覆盖预先确定的列表，无法验证真实场景几何在相机移动、材质筛选和深度变化时，分片是否能保持可见集和透明绘制顺序。

## What Changes

- US1 用 Mesh3D 场景加载和可控扩展覆盖六平面剔除、材质过滤、透明排序和连续帧。
- US2 对照 ThreadManager 多种任务路径与托管作用域，在两种后端读回并分离准备和提交耗时。

## Non-goals

不改变编辑器默认渲染策略，不给 GPUGraph 添加多写者，不模拟交换链帧率。

## Capabilities

### New Capabilities

- `scene-visibility-preparation` — 验证移动视口内的可见性准备、顺序与 GPU 结果。

### Modified Capabilities

无。

## Impact

T9 计划在香港时间 06:35 前完成。涉及GPUBackendTester、ThreadManagedBench、T0 采样工具和设计网页。
