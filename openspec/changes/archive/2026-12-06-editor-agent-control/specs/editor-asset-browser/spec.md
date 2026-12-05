# editor-asset-browser 增量

## MODIFIED Requirements

### Requirement: 协议加法必须以 PROTOCOL.md 为唯一事实源且三处镜像一致

新增 MUST 仅为加法：命令 `list-assets`（非对象作用域）、事件 `assets-changed`（无 objectId，`fields: { added: number; removed: number }`）、类型 `AssetEntry`（**path/kind 两字段，极简**——用户裁定条目只有资源路径+资源类型）、错误码 `E_ASSET_ROOT`；asset-browser-v2 加：命令 `asset-details`、错误码 `E_ASSET_DETAILS`、握手测试门控字段 `assetV2`；editor-agent-control 加：命令 `ui-screenshot`/`ui-action`/`ui-query`（门控 `CASCADED_EDITOR_AGENT`，行为见 editor-agent-control 能力）、错误码 `E_AGENT_DISABLED` 与 `E_AGENT_MINIMIZED`、args 扩展字段 `target`/`expression`。MUST 先改 `Scripting/Managed/Editor/PROTOCOL.md`，再镜像 `EditorWeb/src/protocol.ts` 与 `EditorProtocol.cs`，字段名/错误码逐字一致。协议版本 MUST 保持 1。**路径基准只有一套**（unified-content-resource-model D6）：所有条目 `path` 相对内容根 `CAResources`；`source-omitted` 的 path 是取回目录（相对工程根）；`shader-module` 的 path 是虚拟路径（库文件名 + `/` + 内容根相对源路径），仅作树分组与 asset-details 查询键，不对应磁盘文件。既有命令/错误码的形状语义 MUST NOT 改动；命令集十条、事件集三条、错误码十条。

#### Scenario: 三处镜像逐字一致

- **WHEN** 按字段表逐一核对 PROTOCOL.md / protocol.ts / EditorProtocol.cs 的命令与错误码定义
- **THEN** 字段名与错误码 MUST 逐字一致（字段表比对，非名字计数）；协议版本 MUST 均为 1；既有命令形状不变；命令集 MUST 为十条、错误码 MUST 为十条（含 E_ASSET_ROOT、E_ASSET_DETAILS、E_AGENT_DISABLED、E_AGENT_MINIMIZED）

#### Scenario: 路径基准单一口径

- **WHEN** 核对 PROTOCOL.md 路径基准段
- **THEN** MUST 写明所有条目 path 相对内容根 `CAResources`（单基准，unified-content-resource-model D6）、shader-module 虚拟路径只作分组/查询键；三处镜像 MUST 一致；前端 MUST NOT 按种类切换基准
