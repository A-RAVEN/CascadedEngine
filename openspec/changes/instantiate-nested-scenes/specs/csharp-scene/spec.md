## MODIFIED Requirements

### Requirement: 场景必须能保存为带版本 JSON 并加载还原

场景 MUST 能经 `SceneCodec.Save(Scene, path)` 保存为带 `formatVersion` 的 JSON 文件、经 `SceneCodec.Load(path)` 加载还原。无扩展组件且无稳定身份/子场景实例扩展字段时：含 Camera 写 3，无 Camera 时纯内联写 1、含网格引用写 2；至少一项扩展组件存在且无稳定身份/子场景实例扩展字段时写 4；包含场景顶层 `assetGuid`、渲染稳定引用（`meshGuid`/`shaderGuid`）或实体 `sceneInstance` 时写 5；五个版本（v1–v5）均可读。外层及既有字段 MUST 沿用 System.Text.Json 手写读写，扩展组件的类型化读写 MUST 使用生成的 C# 组件描述，MUST NOT 依赖跨 ABI 记录编解码或反射序列化。往返 MUST 保留实体 id、名称、Transform 各分量、MeshRenderer 各字段、Camera 各参数、扩展组件身份/版本/数据以及可选 `assetGuid` 与 `sceneInstance` 覆盖清单。

#### Scenario: v5 子场景实例与稳定身份往返且 v1–v4 完全兼容

- **WHEN** 保存包含 `sceneInstance`（含 `sourceSceneGuid`、`sourceScenePath`、`instanceId`、`sourceEntityId`、`overrides`）的场景再加载，以及保存不含任何 v5 扩展字段的旧场景
- **THEN** 含 `sceneInstance` 的场景 MUST 写出 `formatVersion=5` 并逐字段无损还原；不含 v5 扩展字段的场景 MUST 仍按原规则写出 v1–v4，所有历史 v1–v4 文件读取行为零破坏；v5 非法 `sceneInstance` 结构（缺必填字段或空 ID）MUST 抛 `SceneFormatException`
