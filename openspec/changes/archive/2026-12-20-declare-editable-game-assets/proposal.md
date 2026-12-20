## Why

现有游戏数据资产能生成读写代码，资产浏览器却无法根据项目声明新建文件。Gold 和 Grass 需要共享 .mat 后缀，同时保留各自的数据类型。

## What Changes

- 扩展 AssetType 并生成可选的扩展名、图标类别和创建菜单描述。同一后缀允许多个类型，文件内 type 和 version 决定解码方式。
- 在现有 CEF 资产树按目录右键创建，按声明分组、命名和选中。由宿主校验目标并写入默认数据，原有详情和场景操作继续可用。
- 约束源文件、运行产物和登记的一致性。为后续 Inspector 提供按当前版本选中资产的入口。

## Non-goals

不在浏览器内直接写文件，不增加删除、重命名、任意导入或 Shader 选择。保留未声明菜单的现有资产用法。

## Capabilities

### New Capabilities

- `game-asset-authoring` — 项目资产声明、发现和安全创建。

### Modified Capabilities

- `editor-asset-browser` — 仅对声明了创建能力的工程增加受控操作，更新协议字段与镜像验收。

## Impact

ASSET-01，可先做。涉及 Scripting/AssetGenerator、Managed/Assets、编辑器协议、EditorWeb 和现有资产测试。
