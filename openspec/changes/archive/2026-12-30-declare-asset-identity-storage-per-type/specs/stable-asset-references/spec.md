# stable-asset-references Specification (Delta)

## MODIFIED Requirements

### Requirement: Godot 4 混合资源身份存储与内存索引

`Scripting.Managed.Assets` MUST 提供维度无关的混合资源身份契约（`AssetIdentityIndex` 与 `.meta` 读写辅助），并统一通过 `AssetTypeCapabilities.ResolveIdentityStorage` 按资源类型声明决定身份存储模式：判定为 `EmbeddedHeader` 的引擎自有结构化文本资产（如 `.scene`、`[GameAsset]` 及显式声明的自定义扩展名）MUST 将稳定标识 `"assetGuid"` 直接存于顶层 JSON 文件头且 MUST NOT 生成旁路 `.meta`；判定为 `SidecarMeta` 的外部原生源文件（如 `.png`、`.obj`、`.slang`、`.wav` 等）MUST 在建立引用、创建或显式迁移时通过旁路 `<file>.meta`（`{ "formatVersion": 1, "guid": "<uuid-d>" }`）记录稳定标识；判定为 `None` 的文件夹、`.cs` 源码、机器产物与非身份运行时文件 MUST NOT 生成 `.meta` 或文件头 `assetGuid`；只读枚举与索引扫描 MUST NOT 擅自向磁盘写入 `.meta`，且发现非 `SidecarMeta` 目标旁存在违规 `.meta` 时 MUST 在 `MalformedMetas` 中显式诊断而不收入索引。

#### Scenario: 混合存储按类型策略分发且无目录与自有资产冗余 `.meta`
- **WHEN** 在内容根创建子目录 `Props`、场景 `Props/Room.scene`、`[GameAsset]` 材质 `Props/Wood.mat`、RuntimeUI 样式 `Props/Hud.rcss` 及着色器 `Props/Lit.slang`，并对支持身份的资产登记稳定身份
- **THEN** `Props/Room.scene` 与 `Props/Wood.mat` 顶层 JSON MUST 包含合法 `assetGuid` 且磁盘上 MUST NOT 存在 `Props.meta`、`Props/Room.scene.meta`、`Props/Wood.mat.meta`、`Props/Hud.rcss.meta`；`Props/Lit.slang.meta` MUST 存在且含合法 `guid`；`AssetIdentityIndex` 扫描 MUST 按策略将三者收入双向索引

#### Scenario: 重复 GUID 冲突、孤儿 `.meta` 与违规 `.meta` 显式诊断
- **WHEN** 两个不同文件声明了相同的 `guid`，或磁盘上存在没有对应源文件的孤儿 `Ghost.png.meta`，或在非 `SidecarMeta` 目标（如 `Room.scene`、`Script.cs`、`Hud.rcss`）旁存在手工误放的 `.meta`
- **THEN** `AssetIdentityIndex` MUST 在 `DuplicateGuids` 中同时点名冲突路径且解析返回冲突错误，在 `OrphanMetas` 报告 `Ghost.png.meta`，并在 `MalformedMetas` 显式报告违规 `.meta` 且不将其采纳进 `GuidToPath`
