## MODIFIED Requirements

### Requirement: 由项目声明资产类别和创建菜单

项目 MUST 能在通用资产声明中指定扩展名和菜单。宿主 SHALL 使用当前脚本版本生成的描述，按稳定类型 ID 及版本解释载荷，不能从后缀推断具体类型；同时 MUST 将已声明 `[GameAsset]` 类型与引擎内置/扩展 `IAssetCreator` 一同桥接至统一的 `asset-authoring: catalog` 目录（按 `source` 区分 `declared` / `builtin` / `custom`），且不破坏既有版本校验与旧类型读取。

#### Scenario: 相同扩展名独立创建

- **WHEN** 两个类型共用 .mat，另有一个 .config 类型和未声明菜单的传统 JSON 类型，同时目录包含内置 C# 脚本/文件夹/场景/着色器创建器
- **THEN** 前三者按各自菜单与内置项一同出现在统一目录中，选中不同 .mat 项得到不同 type、正确 version 与默认 data。原 JSON 可读且不会被强制改名

#### Scenario: 声明错误和换代

- **WHEN** 编译非法后缀、冲突菜单或从旧菜单提交已退役类型
- **THEN** 错误能定位声明或过期请求，活动描述不被污染，不生成文件
