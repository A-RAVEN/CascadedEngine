## MODIFIED Requirements

### Requirement: 资产浏览器必须是底部通栏独立 dock 浏览资源根下的 ② 阶段文件

编辑器 MUST 有**底部通栏独立资产浏览器 dock**（沿用现有 CEF 面板与可配高度 `CASCADED_EDITOR_DOCK_HEIGHT`，保留原布局。MUST NOT 在浏览器内直接编辑文本文件内容或执行任意未授权导入。仅在宿主显式开启项目资产创作能力 `assetAuthoring` 时，MAY 通过受控 `asset-authoring` 命令创建内置/已声明/扩展注册的资源与文件夹、在内容根内安全重命名、跨目录移动或删除条目、以及在交互桌面下定位文件，且将选择或拖动交给宿主）。浏览改**源文件文件夹树**（Unity Project 式）：**枚举根改内容根 CAResources**（不再 CAAssets），源文件按目录派生可展开树、文件叶子，同时 `list-assets` 结果以纯加法提供 `directories: string[]` 以使新建空文件夹可见，且自动隐藏内部旁路 `*.meta` 元数据文件不污染资产树。**未知扩展名 MUST 落 file 种类（保留现有行为，不静默丢）**；.hdr/.fbx/.hlsl/.hslang/.txt 均显示。**产物按 kind 隐藏**（shader-library/script/texture/mesh 不进树），不按扩展名白名单丢弃。`AssetEntry` 条目仍极简 path+kind（path 相对 CAResources）。刷新/空根空态/门面失败显式 E_ASSET_ROOT 保留。

#### Scenario: 文件夹树派生、空目录枚举、隐藏 `.meta` 与产物按 kind 隐藏

- **WHEN** 内容根预置功能文件夹（Foo.cs/Foo.slang/Foo.png + 旁路 Foo.png.meta）+ 空目录 `EmptySub` + 产物（shLib/.tex）+ 未知 Notes.txt，list-assets 渲染
- **THEN** MUST 返回文件条目（源文件叶子 + Notes.txt kind=file）并在 `directories` 中包含 `EmptySub`；MUST NOT 显示 `Foo.png.meta` 及 shLib/.tex 产物条目；未知扩展名 MUST NOT 静默消失

### Requirement: 协议加法必须以 PROTOCOL.md 为唯一事实源且三处镜像一致

新增 MUST 仅为加法：命令 `list-assets`（非对象作用域，返回 `assets` 与可选加法字段 `directories`）、事件 `assets-changed`（无 objectId，`fields: { added: number; removed: number }`）、类型 `AssetEntry`（**path/kind 两字段，极简**）、错误码 `E_ASSET_ROOT`、`asset-details` / `E_ASSET_DETAILS`、`ui-screenshot` / `ui-action` / `ui-query` / `E_AGENT_DISABLED` / `E_AGENT_MINIMIZED`、`scene-asset-action` / `E_SCENE_EDIT`、`asset-authoring` / `E_ASSET_AUTHORING`。MUST 先改 `Scripting/Managed/Editor/PROTOCOL.md`，再镜像 `EditorWeb/src/protocol.ts` 与 `EditorProtocol.cs`，字段名/错误码逐字一致。协议版本 MUST 保持 1。`asset-authoring` 请求按 `action` 区分 `catalog`、`create`、`select`、`drag`、`rename`、`move`、`delete` 与 `reveal`：`move` 传 `path` 与目标 `directory`，成功返回新相对 `path`。命令集十二条、事件集三条、错误码十二条。

#### Scenario: 三处镜像逐字一致

- **WHEN** 按字段表逐一核对 PROTOCOL.md / protocol.ts / EditorProtocol.cs 的命令与错误码定义
- **THEN** 字段名与错误码（含 `asset-authoring` 的 `move` 动作）MUST 逐字一致；协议版本 MUST 均为 1；既有命令形状不变；命令集 MUST 为十二条、错误码 MUST 为十二条
