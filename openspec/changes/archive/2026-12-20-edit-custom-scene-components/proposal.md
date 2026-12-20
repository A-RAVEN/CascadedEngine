## Why

工程有了可存盘的组件后，策划仍需通过工具修改每个实体的参数。Inspector 可直接消费脚本版本提供的字段描述，避免为每个组件手写面板。

## What Changes

- 在 EditorSceneDocument.DrawInspector 增加组件增删与类型化字段编辑。
- 用工程和独立包的 3D 示例数据跑通保存、重开、试玩与重载，缺少类型时提供只读提示。

## Non-goals

不创建物理世界，不实现自定义面板 SDK、多选、通用撤销栈、Gizmo 或运行态编辑。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `editor-scene-editing` — 由生成描述驱动的组件编辑与安全提交。

## Impact

3D-04。依赖 persist-custom-scene-components。使用现有 ImGui 编辑器、脚本版本描述及场景文档入口，不依赖具体渲染管线。
