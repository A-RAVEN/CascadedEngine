## Why

编辑器已有场景 Inspector。项目应能通过同一窗口修改 .mat 和普通配置，避免每新增一种数据类型都要写 UI。

## What Changes

- 从生成的字段描述绘制控件，补齐向量、颜色和范围属性以及嵌套数据的编辑。
- 以独立资产文档持有未保存值，在受控边界发布有效修改，提供保存、恢复和切换保护。
- 用两个同类型资产和一种非材质配置检查字段定位、错误回退及重开结果。

## Non-goals

不引入材质专用面板或运行时反射。引用控件由 ASSET-03 提供，历史和脚本切换增强归 ASSET-04。

## Capabilities

### New Capabilities

- `game-asset-inspector` — 可复用的字段编辑、独立资产文档与单项保存。

### Modified Capabilities

- `csharp-resource-registry` — 明确按登记代次接管持久化的例外，普通登记仍然全量写回。

## Impact

ASSET-02，依赖 ASSET-01。涉及生成器、资产库、ImGuiEditorShell 和 Inspector。与 3D-04 共享控件能力，保留场景文档的所有权。
