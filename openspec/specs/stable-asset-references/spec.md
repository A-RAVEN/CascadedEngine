# stable-asset-references Specification

## Purpose

定义引擎的 Godot 4 混合资源身份存储规则（自有结构化文本资产文件头内嵌 `assetGuid`、外部原生源文件按需旁路 `.meta`、目录零 `.meta`）、内存级双向索引与冲突/孤儿诊断、双写 `{ guid, path }` 引用解析与旧路径兼容迁移，以及受控跨目录移动、副本重签与只读静态校验工具契约。

## Requirements

### Requirement: Godot 4 混合资源身份存储与内存索引

`Scripting.Managed.Assets` MUST 提供维度无关的混合资源身份契约（`AssetIdentityIndex` 与 `.meta` 读写辅助），并统一通过 `AssetTypeCapabilities.ResolveIdentityStorage` 按资源类型声明决定身份存储模式：判定为 `EmbeddedHeader` 的引擎自有结构化文本资产（如 `.scene`、`[GameAsset]` 及显式声明的自定义扩展名）MUST 将稳定标识 `"assetGuid"` 直接存于顶层 JSON 文件头且 MUST NOT 生成旁路 `.meta`；判定为 `SidecarMeta` 的外部原生源文件（如 `.png`、`.obj`、`.slang`、`.wav` 等）MUST 在建立引用、创建或显式迁移时通过旁路 `<file>.meta`（`{ "formatVersion": 1, "guid": "<uuid-d>" }`）记录稳定标识；判定为 `None` 的文件夹、`.cs` 源码、机器产物与非身份运行时文件 MUST NOT 生成 `.meta` 或文件头 `assetGuid`；只读枚举与索引扫描 MUST NOT 擅自向磁盘写入 `.meta`，且发现非 `SidecarMeta` 目标旁存在违规 `.meta` 时 MUST 在 `MalformedMetas` 中显式诊断而不收入索引。

#### Scenario: 混合存储按类型策略分发且无目录与自有资产冗余 `.meta`

- **WHEN** 在内容根创建子目录 `Props`、场景 `Props/Room.scene`、`[GameAsset]` 材质 `Props/Wood.mat`、RuntimeUI 样式 `Props/Hud.rcss` 及着色器 `Props/Lit.slang`，并对支持身份的资产登记稳定身份
- **THEN** `Props/Room.scene` 与 `Props/Wood.mat` 顶层 JSON MUST 包含合法 `assetGuid` 且磁盘上 MUST NOT 存在 `Props.meta`、`Props/Room.scene.meta`、`Props/Wood.mat.meta`、`Props/Hud.rcss.meta`；`Props/Lit.slang.meta` MUST 存在且含合法 `guid`；`AssetIdentityIndex` 扫描 MUST 按策略将三者收入双向索引

#### Scenario: 重复 GUID 冲突、孤儿 `.meta` 与违规 `.meta` 显式诊断

- **WHEN** 两个不同文件声明了相同的 `guid`，或磁盘上存在没有对应源文件的孤儿 `Ghost.png.meta`，或在非 `SidecarMeta` 目标（如 `Room.scene`、`Script.cs`、`Hud.rcss`）旁存在手工误放的 `.meta`
- **THEN** `AssetIdentityIndex` MUST 在 `DuplicateGuids` 中同时点名冲突路径且解析返回冲突错误，在 `OrphanMetas` 报告 `Ghost.png.meta`，并在 `MalformedMetas` 显式报告违规 `.meta` 且不将其采纳进 `GuidToPath`

### Requirement: 双写引用解析、跨目录移动不断链与旧路径平滑迁移

资源引用持久化 MUST 支持双写格式 `{ "guid": "<uuid>", "path": "<relativePath>" }` 并 100% 兼容旧版纯相对路径字符串。解析引用时 MUST 优先按 `guid` 在 `AssetIdentityIndex` 中解析当前真实路径（支持重命名与跨目录移动后不断链）；当 `guid` 缺失或未命中时 MUST 回退尝试 `path` 恢复并标记回退状态；当目标确实缺失时 MUST 保留原 `guid` 与 `path` 并返回可读诊断（点名期望类型、原路径/GUID 与原因），保存无关字段时不得破坏或静默清空原引用。

#### Scenario: 重命名与跨目录移动被引用资产后引用自动解析

- **WHEN** 场景与 `[GameAsset]` 引用了 `Models/Crate.mat`（含 `guid` + `path`）及外部资产 `Textures/Wood.png`（含 `.meta`），随后通过 `RenameEntry` / `MoveEntry` 将它们分别重命名并移动到 `Archive/Props/CrateV2.mat` 与 `Archive/Tex/Wood2.png`
- **THEN** 原 `.meta` 随外部文件同步移动且 GUID 不变；重新加载/解析引用时 MUST 自动解析到新路径 `Archive/Props/CrateV2.mat` 与 `Archive/Tex/Wood2.png` 而不报错

#### Scenario: 旧版纯路径文件兼容与缺失引用可定位保留

- **WHEN** 加载不含 `guid` 的旧版 v1–v4 场景或旧版字符串引用 `[GameAsset]`，以及加载指向已删除目标的引用并修改保存无关字段
- **THEN** 旧版纯路径引用 MUST 正常解析；缺失引用 MUST 报告包含原 `path`/`guid` 与原因的诊断且保存后原引用字段保持不变，显式清空才写为 `null`

### Requirement: 受控跨目录移动、副本重签与静态资产校验工具

`AssetDatabase` MUST 提供受控 `MoveEntry`（复用 `AuthoringPath`/`CheckSegment`/双根子树 `ReparsePoint` 预检，禁止把目录移入自身或子目录，受 `Play.Busy` 与打开场景守卫约束）与 `DuplicateEntry`（强制为副本签发新 GUID 防止碰撞）。仓库 MUST 提供只读静态校验工具 `Tools/check_assets.py`（及隔离单测 `Tools/test_check_assets.py`），可离线扫描任意工程的 `CAResources` 并对重复 GUID、孤儿 `.meta`、损坏 `.meta` 与断链引用返回非零退出码与精确定位。

#### Scenario: 移动守卫与副本重签

- **WHEN** 尝试将目录 `Props` 移动到 `Props/Sub`、将文件移出内容根 `../escape` 或在试玩期间调用 `asset-authoring: move`，以及对含稳定 GUID 的资产调用 `DuplicateEntry`
- **THEN** 所有非法移动 MUST 被拒绝且源/目标完好无损；合法 `DuplicateEntry` 产出的副本 MUST 拥有与原资产不同的全新 GUID 且不触发重复冲突

#### Scenario: 静态校验脚本检出冲突与孤儿 `.meta`

- **WHEN** 在隔离临时工程上运行 `python -B Tools/check_assets.py --project <temp>`（分别构造干净工程、重复 GUID、孤儿 `.meta` 与损坏 `.meta`）
- **THEN** 干净工程 MUST 返回退出码 `0`；每类异常构造 MUST 返回非零退出码并输出对应文件路径与原因
