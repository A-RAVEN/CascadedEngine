## Why

画廊验证的是离屏视口。真实编辑文档与试玩会话还需要一套由项目选择的 ECS 投影，方便场景中的材质组件参与绘制。

## What Changes

- 在选择 ECS 的 Mesh3D 工程变体中（显式选入 Ecs 目录，原工程继续可独立构建）把编辑场景按实体 UUID 投影到独立预览数据。
- 试玩从当前内存快照建立自己的 World，停止后恢复编辑视图。
- 覆盖文档切换、重载、组件变化和旧场景。

## Non-goals

不强制场景层引用 ECS，不在编辑空闲期间启动玩法，不改变既有场景版本或增加材质编辑控件。

## Capabilities

### New Capabilities

- `ecs-scene-views` — 工程内的预览投影与试玩生命周期。

### Modified Capabilities

无。

## Impact

MAT-04，依赖 MAT-03 和 3D-02～03。涉及 Mesh3D、现有场景编辑和试玩公开入口、EcsEditor 回归。
