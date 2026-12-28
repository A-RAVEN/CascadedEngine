## MODIFIED Requirements

### Requirement: 资产浏览器必须是底部通栏独立 dock 浏览资源根下的 ② 阶段文件

编辑器 MUST 有**底部通栏独立资产浏览器 dock**（沿用现有 CEF 面板与可配高度 `CASCADED_EDITOR_DOCK_HEIGHT`，保留原布局。MUST NOT 在浏览器内直接编辑文本文件内容或执行任意未授权导入。仅在宿主显式开启项目资产创作能力 `assetAuthoring` 时，MAY 通过受控 `asset-authoring` 命令创建内置/已声明/扩展注册的资源与文件夹、在内容根内安全重命名或删除条目、以及在交互桌面下定位文件，且将选择或拖动交给宿主）。浏览改**源文件文件夹树**（Unity Project 式）：**枚举根改内容根 CAResources**（不再 CAAssets），源文件按目录派生可展开树、文件叶子，同时 `list-assets` 结果以纯加法提供 `directories: string[]` 以使新建空文件夹可见。**未知扩展名 MUST 落 file 种类（保留现有行为，不静默丢）**；.hdr/.fbx/.hlsl/.hslang/.txt 均显示。**产物按 kind 隐藏**（shader-library/script/texture/mesh 不进树），不按扩展名白名单丢弃。`AssetEntry` 条目仍极简 path+kind（path 相对 CAResources）。刷新/空根空态/门面失败显式 E_ASSET_ROOT 保留。

#### Scenario: 文件夹树派生、空目录枚举与产物按 kind 隐藏

- **WHEN** 内容根预置功能文件夹（Foo.cs/Foo.slang/Foo.png）+ 空目录 `EmptySub` + 产物（shLib/.tex）+ 未知 Notes.txt，list-assets 渲染
- **THEN** MUST 返回文件条目（源文件叶子 + Notes.txt kind=file）并在 `directories` 中包含 `EmptySub`；MUST NOT 显示 shLib/.tex 产物条目；未知扩展名 MUST NOT 静默消失

#### Scenario: 源条目与真实源文件逐条一致

- **WHEN** 内容根预置已知源文件，list-assets
- **THEN** 源条目 MUST 与真实源文件逐条一致（path/kind）；path MUST 相对 CAResources

#### Scenario: 刷新可见新增

- **WHEN** 首次 list-assets 后向内容根新增一个源文件，再发 list-assets
- **THEN** 第二次 MUST 含新增源条目；条目数 MUST +1

#### Scenario: 空根显示空态

- **WHEN** 内容根存在但无文件，list-assets
- **THEN** MUST 空数组（ok=true）；前端空态文案，MUST NOT 报错

### Requirement: 协议加法必须以 PROTOCOL.md 为唯一事实源且三处镜像一致

新增 MUST 仅为加法：命令 `list-assets`（非对象作用域，返回 `assets` 与可选加法字段 `directories`）、事件 `assets-changed`（无 objectId，`fields: { added: number; removed: number }`）、类型 `AssetEntry`（**path/kind 两字段，极简**——用户裁定条目只有资源路径+资源类型）、错误码 `E_ASSET_ROOT`；asset-browser-v2 加：命令 `asset-details`、错误码 `E_ASSET_DETAILS`、握手测试门控字段 `assetV2`；editor-agent-control 加：命令 `ui-screenshot`/`ui-action`/`ui-query`（门控 `CASCADED_EDITOR_AGENT`，行为见 editor-agent-control 能力）、错误码 `E_AGENT_DISABLED` 与 `E_AGENT_MINIMIZED`、args 扩展字段 `target`/`expression`。MUST 先改 `Scripting/Managed/Editor/PROTOCOL.md`，再镜像 `EditorWeb/src/protocol.ts` 与 `EditorProtocol.cs`，字段名/错误码逐字一致。协议版本 MUST 保持 1。**路径基准只有一套**（unified-content-resource-model D6）：所有条目 `path` 相对内容根 `CAResources`；`source-omitted` 的 path 是取回目录（相对工程根）；`shader-module` 的 path 是虚拟路径（库文件名 + `/` + 内容根相对源路径），仅作树分组与 asset-details 查询键，不对应磁盘文件。既有命令/错误码的形状语义 MUST NOT 改动；本批增加非对象作用域命令 `scene-asset-action`（参数 action、path）和错误码 `E_SCENE_EDIT`。welcome 可加可选布尔能力字段 `sceneEditing`，仅为 true 时网页提供场景操作。增加可选 welcome.assetAuthoring 和非对象作用域命令 `asset-authoring`，新增错误码 E_ASSET_AUTHORING。请求按 action 区分 `catalog`、`create`、`select`、`drag`、`rename`、`delete` 与 `reveal`：`catalog` 返回统一菜单（含内置、已声明 `[GameAsset]` 与扩展创建器，带 `source` 与 `defaultName`/`isDirectory`）；`create` 提交声明版本、类型 ID、目录和叶名；`select` 传源路径与选择序号；`drag` 携带源键和短期手势标识；`rename` 传 `path` 与 `newName`；`delete` 与 `reveal` 传 `path`。后续功能按能力协商启用，未启用操作须拒绝。命令集十二条、事件集三条、错误码十二条。

#### Scenario: 三处镜像逐字一致

- **WHEN** 按字段表逐一核对 PROTOCOL.md / protocol.ts / EditorProtocol.cs 的命令与错误码定义
- **THEN** 字段名与错误码 MUST 逐字一致（字段表比对，非名字计数）；协议版本 MUST 均为 1；既有命令形状不变；命令集 MUST 为十二条、错误码 MUST 为十二条（含 E_ASSET_ROOT、E_ASSET_DETAILS、E_AGENT_DISABLED、E_AGENT_MINIMIZED、E_ASSET_AUTHORING）

#### Scenario: 路径基准单一口径

- **WHEN** 核对 PROTOCOL.md 路径基准段
- **THEN** MUST 写明所有条目 path 相对内容根 `CAResources`（单基准，unified-content-resource-model D6）、shader-module 虚拟路径只作分组/查询键；三处镜像 MUST 一致；前端 MUST NOT 按种类切换基准

#### Scenario: 浏览器将所选条目的路径交给编辑文档

- **WHEN** ImGui 壳内选中场景文件并点击打开，或选中已导入 OBJ 并点击添加
- **THEN** 网页 MUST 通过 scene-asset-action 传 open 或 add-mesh 和对应内容根相对 path，服务端根据 open 的相对 path 确定场景资源键，通过 AssetDatabase 实例化编辑文档；同一 requestId 收到操作结果。旧客户端可继续浏览；普通浏览、选中或展开节点本身不修改文档

#### Scenario: 项目授权的资产操作

- **WHEN** 旧客户端照常浏览，新客户端分别连接未启用和已启用资产创作的宿主
- **THEN** 缺少能力时不显示新建/重命名/删除入口且直发写请求被拒绝。启用时按当版统一目录提交创建、重命名、删除或定位并以 requestId 对账，成功刷新选中，失败显示原因。选择或拖动本身不写文件或更改场景，过期选择不能覆盖当前目标
