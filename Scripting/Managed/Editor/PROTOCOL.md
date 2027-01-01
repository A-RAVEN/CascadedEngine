# 编辑器命令协议 v1

本文件是编辑器服务（`Scripting/Managed/Editor/`）与面板前端（`EditorWeb/src/protocol.ts`）两侧类型的
**唯一事实源**。C# 记录与 TS 类型逐字段镜像本文件；改协议必须先改本文件，再改两侧（任务判据：两侧
字段名与本文件逐条 grep 对拍）。协议版本号随不兼容改动递增；v1 是首切片。

## 1. 传输与会话

- 端点：`ws://localhost:<port>/ws`（`<port>` 默认 18390，`CASCADED_EDITOR_PORT` 可配）。
- 帧：**文本帧**，UTF-8 编码的 JSON 对象。二进制帧不支持（收到即按 `E_BAD_MESSAGE` 处理并断开）。
- 一个连接一条会话：客户端先发 `hello`，收到 `welcome` 之后才能发 `command`；`hello` 之前到达的
  `command` 按 `E_BAD_MESSAGE` 处理并断开。
- 事件（`event`）可随时到达，与命令结果（`result`）交错；两侧都按 `requestId` 配对结果，事件不占
  `requestId`。**`result` 只发给发起该 `requestId` 的那条连接；`event` 广播给所有已连接客户端**。
- 线程边界（对客户端的可见语义）：命令在**引擎主线程的下一次 Tick** 执行；`result` 在命令执行完成
  之后才发出。因此"收到 ok"等价于"引擎侧改动已生效"，客户端不得把本地显示当成成功。

## 2. 消息形状

所有消息都是带 `type` 字段的 JSON 对象。字段名区分大小写。

### 2.1 C→S `hello`

```json
{ "type": "hello", "protocolVersion": 1 }
```

### 2.2 S→C `welcome`

```json
{ "type": "welcome", "protocolVersion": 1,
  "objects": [ { "id": 1, "title": "编辑器窗口", "width": 1280, "height": 720 } ] }
```

`objects` 是当前仍有效的对象快照（首切片 0 或 1 个）。

### 2.3 C→S `command`

```json
{ "type": "command", "requestId": 7, "command": "set-title", "objectId": 1,
  "args": { "title": "新标题" } }
```

- `requestId`：整数，由客户端分配，连接内不要求唯一，但客户端应保证在收到对应结果前不重复，否则
  结果无法区分。服务端原样回填。
- `command`：`get-object` / `list-objects` / `set-title` / `set-size` / `undo` / `list-assets` / `asset-details` /
  `scene-asset-action` / `asset-authoring` / `anim-inspect` / `set-cef-mode` / `ui-screenshot` / `ui-action` / `ui-query`（后三条是 agent 控制命令，见 2.8；命令集共十四条）。
- `objectId`：对象编号。对象作用域命令（`get-object` / `set-title` / `set-size` / `undo`）必填；
  **非对象作用域命令**（`list-objects` / `list-assets` / `asset-details` / `scene-asset-action` / `asset-authoring` /
  `anim-inspect` / `set-cef-mode` / `ui-screenshot` / `ui-action` / `ui-query`）不使用该字段（缺省即可，给了也被忽略）。
- `args`：
  - `get-object`：无（可省略）。
  - `list-objects`：无（可省略）。
  - `list-assets`：无（可省略）—— 资产枚举不接受参数：根路径来自资源注册表门面，没有分页/过滤参数。
  - `asset-details`：`{ "path": <string>, "kind": <string> }`，两者都必须是非空字符串。`kind` 必须是该条目在
    `list-assets` 结果里的种类（**必带**：`shader-module` 的虚拟路径与真实文件无法靠路径形态可靠区分）。
  - `set-title`：`{ "title": <string> }`。
  - `set-size`：`{ "width": <int>, "height": <int> }`，两者都必须 **> 0**；宽度还必须是
    **视口宽**（即 `宽度 > 面板宽`，面板宽默认 320、`CASCADED_EDITOR_PANEL_WIDTH` 可配），高度必须
    **> dock 高**（即 `高度 > 底部资产浏览器 dock 的高`，dock 高默认 240、`CASCADED_EDITOR_DOCK_HEIGHT`
    可配），否则 `E_INVALID_ARG`（杜绝视口宽 ≤ 0 或视口高 = 高 − dock 高 ≤ 0）。
  - `undo`：无（可省略）。
  - `ui-screenshot`：`{ "target": <string>, "selftest"?: <string> }`，`target` 必填：`window`（整帧）或
    `panel:<ImGui 窗口名>`（按该窗矩形裁剪）。字段语义与 `selftest` 取值见 2.8。
  - `ui-action`：`{ "target"?: <string>, "expression"?: <string>, "selftest"?: <string> }`，`target` 与
    `expression` **二选一必填**：给 `target` = `select-tab`（切到该 ImGui 窗口的页签），给 `expression` =
    `page-eval`（在该面板页面里求值）。两者同给或都不给 = `E_BAD_MESSAGE`（args 形状不符）。
  - `ui-query`：`{ "selftest"?: <string> }`，无必填字段。
  - `anim-inspect`：`{ "entityId"?: <string>, "format"?: "json" | "mermaid" }`（`args` 可省略，默认 `format = "json"`）。用于内嵌只读动画拓扑页 `anim-graph.html` 拉取 `anim.inspect` 快照或 `stateDiagram-v2` 文本；非字符串返回 `E_BAD_MESSAGE`，非法 `format` 返回 `E_INVALID_ARG`。
  - `set-cef-mode`：`{ "mode": "assets" | "anim-graph" }`（`args` 与 `mode` 均必填，用于单实例 CEF 面板内嵌模式切换；缺 `args` 返回 `E_BAD_MESSAGE`，`mode` 缺失/非字符串/非枚举值返回 `E_INVALID_ARG`）。

### 2.4 S→C `result`

成功：

```json
{ "type": "result", "requestId": 7, "ok": true, "value": { ... } }
```

失败：

```json
{ "type": "result", "requestId": 7, "ok": false,
  "error": { "code": "E_OBJECT_INVALIDATED", "message": "对象 1 已失效（目标窗口已关闭）" } }
```

`value` 的形状：

| 命令 | `value` |
|---|---|
| `get-object` | `{ "object": { id, title, width, height } }` |
| `list-objects` | `{ "objects": [ { id, title, width, height }, ... ] }` |
| `set-title` | `{ "object": { id, title, width, height } }`（执行后的状态） |
| `set-size` | `{ "object": { id, title, width, height } }`（执行后的状态） |
| `undo` | `{ "object": { id, title, width, height } }`（撤销后的状态） |
| `list-assets` | `{ "assets": [ AssetEntry, ... ], "directories"?: [ <string>, ... ] }`（条目形状见 2.6；目录存在但无文件时 `assets` 为空数组，可选加法字段 `directories` 列出内容根全部合法相对子目录含空目录。条目既含资产根的文件条目，也含显示提供者产出的源条目与略去标记条目） |
| `asset-details` | `{ "path": <string>, "kind": <string>, "exists": <bool>, ... }`（按需详情，形状见 2.7；不存在/非法路径回错误 `E_ASSET_DETAILS`） |
| `ui-screenshot` | `{ "path": <string>, "width": <int>, "height": <int> }`（PNG 的**绝对路径**，落盘在 `<统一临时根>\agent-shots\`；形状见 2.8） |
| `ui-action` | `{ "action": <string>, "window": <string>, "selected": <string>, "result": <any> }`（`action` = `select-tab` 时 `window` / `selected` 有值；`action` = `page-eval` 时只有 `result`；见 2.8） |
| `asset-authoring` | 见 2.9 |
| `scene-asset-action` | `{ "message": <string> }`（见场景资产操作） |
| `anim-inspect` | `format = "json"` 时为 `anim.inspect` 拓扑与实时态 JSON 对象；`format = "mermaid"` 时为 `stateDiagram-v2` 字符串 |
| `set-cef-mode` | `{ "mode": "assets" \| "anim-graph" }`（切换后 `CefPanelHost` 当前模式真值） |
| `ui-query` | `{ "tick": <int>, "cpp": { ... }, "shell": { ... }, "page": { ... } }`（分组聚合，见 2.8） |

对象快照 `object` 的字段类型：`id`、`width`、`height` 为整数，`title` 为字符串。
资产条目 `AssetEntry` 的字段与取值范围见 2.6。

### 2.5 S→C `event`

```json
{ "type": "event", "event": "object-changed", "objectId": 1, "fields": { "title": "新标题" } }
```

- `objectId`：`object-changed` / `object-invalidated` **必填**；`assets-changed` **不带该字段**（资产
  变化不是某个对象的变化，客户端不得因缺 `objectId` 而拒绝这条事件）。
- `object-changed`：`fields` 只含本次变化的字段（`title` / `width` / `height` 的子集）。来源：命令
  执行成功，或窗口尺寸回调（外部改窗口尺寸）。`undo` 重放也产生它。
- `object-invalidated`：`fields` 为空对象 `{}`。对象已移出注册表；此后同编号命令回
  `E_OBJECT_INVALIDATED`。
- `assets-changed`：广播给所有已连接客户端，`fields` 为 `{ "added": <int>, "removed": <int> }` ——
  本次资产枚举相对**上一次枚举快照**的条目增删数（按 `path` 比对；首次枚举没有上一条快照，不发该
  事件）。某次 `list-assets` 枚举发现与上次快照有差异时发送。另在脚本资产描述成功换代后以 added 和 removed 同为 0 通知客户端重新取当版描述。无文件监听定时器。
  客户端收到后应重发 `list-assets` 重拉列表；`added` / `removed` 只用于提示"有变化"，不携带条目本体。

```json
{ "type": "event", "event": "assets-changed", "fields": { "added": 1, "removed": 0 } }
```

### 2.6 资产条目 `AssetEntry`

`list-assets` 的 `value.assets` 里每一项的形状（字段名区分大小写，两个字段全部必填）。**条目只有资源路径 + 资源类型**
（2026-11-25 用户裁定）：大小 / 修改时间 / 注册状态 / 子条目 / 编号这类固定元数据一律不强制，提供者决定显示什么
（含不存在的历史路径、虚拟条目、略去标记），浏览器忠实渲染。

```json
{ "path": "Shaders/FinalBlit.slang", "kind": "shader-source" }
```

| 字段 | 类型 | 取值 |
|---|---|---|
| `path` | string | 资源路径（正斜杠）。**一律相对内容根 `CAResources`**（unified-content-resource-model D6：删「数据型相对资源根 / 源型相对工程根」双基准），例：`Shaders/FinalBlit.slang`、`Game/GameEntry.cs`、`Docs/Notes.txt`；`source-omitted` 例外：它是**取回目录**（相对工程根，如 `out/build/x64-debug/codegen/bindings`），调用方按它取回完整内容。**`shader-module` 例外（asset-browser-v2）**：虚拟路径 = 库文件名（资源根下的文件名，无目录）+ `/` + 相对内容根的源路径，例：`VulkanShaderLibrary.shLib/Shaders/FinalBlit.slang`；它**不对应磁盘文件**，仅作树分组与 `asset-details` 查询键。`path` 同时是条目的稳定标识（同一次 `list-assets` 结果里不重复） |
| `kind` | string | 资源类型。由扩展名映射（大小写不敏感）：`.shlib`→`shader-library`、`.dll`→`script`、`.tex`→`texture`、`.mesh`→`mesh`、`.res`→`resource`、`.cs`→`csharp-source`、`.slang`→`shader-source`、其它→`file`。**标记类型由显示提供者产出**：`shader-source-missing`（shLib 里历史上编译进库、现在找不到源文件的路径 —— 仍产条目，不静默跳过）、`source-omitted`（明示略去的生成绑定源目录，顶层条目）、`shader-module`（shLib 的每个编译模块一条虚拟子条目，path 见上一行；平铺的 `shader-source` 条目与它并存，重复是语义不是冗余）。**稀疏无源工程只读导入产物投影（ASSET-06）**：仅当 `<project>/AssetArtifacts.json` 存在且对应源文件在 `CAResources/` 缺失时，统一投影 `texture-artifact`（`.tex`）/ `mesh-artifact`（`.mesh`）/ `audio-artifact`（`.aud`）/ `artifact-readonly`（其余已登记导入产物），包含尚未水合的占位条目；无清单的普通工程行为零变更 |

约定：

- **单一路径基准**（unified-content-resource-model D6）：所有条目 `path` 相对内容根 `CAResources`；
  `source-omitted` 的 `path` 是取回目录（相对工程根）；`shader-module` 的 `path` 是虚拟路径（见上）。
  前端不再按 `kind` 区分两套基准。
- **产物按 `kind` 隐藏**（unified-content-resource-model D5）：`shader-library` / `script` / `texture` /
  `mesh` 四种产物**条目本身**不进树；隐藏依据是**种类**，不是扩展名白名单 —— 未知扩展名（`.hdr` / `.fbx` /
  `.txt` …）落 `file` 保留显示，不得静默丢。asset-browser-v2 的 `shader-module` 条目**不是**产物条目：
  它显示在按 path 前缀派生的库目录（`VulkanShaderLibrary.shLib` / `D3D12ShaderLibrary.shLib`）下，
  库目录默认折叠、由用户展开（纯前端行为，服务端只产条目）。
- 资产枚举只做**只读**：不导入、不改文件、不注册/释放资源条目。`list-assets` 结果保留 `assets: AssetEntry[]`
  （极简 `path`+`kind` 两字段），同时以纯加法提供 `directories?: string[]`（内容根 `CAResources` 下全部合法相对子目录，
  含空文件夹，跳过构建产物目录与符号链接目录）供双栏资源浏览器展示空目录。
- 目录存在但无文件 = 合法空态：`ok=true` 且 `assets` 为空数组；门面未绑、资源根为空串、资源根目录不存在、
  内容根不存在、枚举 IO 错误 = `ok=false` 且错误码 `E_ASSET_ROOT`（**不得**用空数组冒充成功）。
- **源条目不得静默降级**：shLib 字节里的历史源路径没有对应源文件时仍产条目（`kind` = `shader-source-missing`），
  不得丢弃；生成绑定源（`out/build/<preset>/codegen/bindings`）不在内容根里、不显示，但**只要有用户 .cs 源**
  就必须有 `source-omitted` 标记条目给出取回目录；内容根不存在 / 不可读时 `list-assets` 回 `E_ASSET_ROOT`
  并点名原因，**不得**用空数组冒充成功。

### 2.7 资产详情 `asset-details`

按需拉取单个条目的详情（列表载荷**不**带详情：`AssetEntry` 维持 path+kind 两字段）。请求：

```json
{ "type": "command", "requestId": 12, "command": "asset-details",
  "args": { "path": "Shaders/FinalBlit.slang", "kind": "shader-source" } }
```

成功结果的 `value` 是详情对象（字段名区分大小写）：

```json
{ "path": "Shaders/FinalBlit.slang", "kind": "shader-source", "exists": true,
  "sizeBytes": 2345, "modifiedUtc": "2026-12-04T12:34:56.7890000Z" }
```

| 字段 | 类型 | 必填 | 含义 |
|---|---|---|---|
| `path` | string | 是 | 回填请求的 `path` |
| `kind` | string | 是 | 回填请求的 `kind` |
| `exists` | bool | 是 | 该条目对应的底层文件是否存在；`shader-module` 的虚拟路径没有磁盘文件，此字段 = 其源文件是否存在 |
| `sizeBytes` | int | 否 | 文件类：文件字节数（`shader-module` 不出现：虚拟路径不对应文件） |
| `modifiedUtc` | string | 否 | 文件类：最后写入时间（ISO 8601 UTC，`"O"` 往返格式）；`shader-module` 不出现 |
| `library` | string | 否 | `shader-module`：所属库文件名（如 `VulkanShaderLibrary.shLib`） |
| `sourcePath` | string | 否 | `shader-module` 或绑定清单产物：相对内容根的源路径（如 `Shaders/FinalBlit.slang`、`Textures/Icon.png`） |
| `sourceExists` | bool | 否 | `shader-module` 或绑定清单产物：源文件当前是否存在 |
| `assetGuid` | string | 否 | ASSET-06 纯加法字段：清单登记的规范小写资产 GUID |
| `sourceState` | string | 否 | ASSET-06 纯加法字段：`"with-source"` \| `"product-only"` \| `"product-missing"` |
| `cacheStatus` | string | 否 | ASSET-06 纯加法字段：`"unknown"` \| `"hit"` \| `"miss"` \| `"unavailable"` |
| `productPath` | string | 否 | ASSET-06 纯加法字段：相对 `CAAssets/` 的导入产物路径 |
| `productExists` | bool | 否 | ASSET-06 纯加法字段：导入产物当前是否在 `CAAssets/` 盘面存在 |
| `importHash` | string | 否 | ASSET-06 纯加法字段：64 位小写 hex 确定性导入哈希 |
| `importerId` | string | 否 | ASSET-06 纯加法字段：导入器稳定标识（如 `builtin.png` / `builtin.obj` / `audio.caau`） |
| `readOnlyHint` | string | 否 | ASSET-06 纯加法字段：无源只读产物的中文提示与拉源指引 |

路由与失败语义：

- **按 `kind` 找注册的显示提供者转发，由提供者回答详情**（每个资产类型的提供者决定自己怎么展示：
  文件类答 stat、shader 类答库内查询、导入产物类答清单与缓存状态）。后端 MUST NOT 出现按 `kind` 分派细节字段的开关 ——
  新增资产类型只需新写提供者并注册，前端与后端路由零改动。
- `path`/`kind` 缺失、不是字符串、路径非法（绝对路径 / 含 `..` 段）、路径不存在、内容根不可用、
  提供者拒绝回答 → `E_ASSET_DETAILS`（`message` 点名原因），**不得**用 `exists:false` 冒充
  「路径不存在」；`exists:false` 只用于两类合法例外：① `shader-module` 的缺源模块；② 经 `<project>/AssetArtifacts.json`
  验证登记、但磁盘尚未水合的导入产物条目（`sourceState: "product-missing"`，未登记路径仍严格返回 `E_ASSET_DETAILS`）。
- 详情是**按需**的：`list-assets` 不返回这些字段；前端选中条目后才发本命令。

### 2.8 agent 控制命令 `ui-screenshot` / `ui-action` / `ui-query`

editor-agent-control 引入的三条命令。它们**非对象作用域**（不带 `objectId`），只对**编辑器 ImGui 壳**
（`CASCADED_EDITOR_UI=imgui` 的 ImGui 门控帧宿主）有意义，且受独立门控约束。

**门控 `CASCADED_EDITOR_AGENT`**：进程环境变量，默认**关**；`1` = 开。关时三条命令都回
`E_AGENT_DISABLED`（`message` 点名门控名）。门控开、但该进程没有 ImGui 门控帧宿主（C++ agent 侧未就绪）
或请求在超时内没有应答时，同样回 `E_AGENT_DISABLED`（`message` 点名是哪一种原因）。

**命令字段表**（args；字段名区分大小写）：

| 命令 | args | 必填 / 取值 |
|---|---|---|
| `ui-screenshot` | `{ "target": string, "selftest"?: string }` | `target` 必填：`window` = 整帧；`panel:<ImGui 窗口名>` = 按该窗矩形裁剪（±1px，取整与 CefPanelHost 的 `waitForSizeNear` 同口径） |
| `ui-action` | `{ "target"?: string, "expression"?: string, "selftest"?: string }` | `target` / `expression` 二选一：`target` = 要切换到的页签所属 ImGui 窗口名（`select-tab`）；`expression` = 面板页面里的 JS 表达式（`page-eval`）。同给或都不给 = `E_BAD_MESSAGE` |
| `ui-query` | `{ "selftest"?: string }` | 无必填 |

`selftest` 是**仅测试用**的红态构造字段（生产客户端不设）：`ui-screenshot` 认 `wrong-src`（捕获 pass 取空源）、
`ui-action` 认 `no-inject`（注入点跳过）、`ui-query` 认 `stale-query`（回上一 tick 缓存）。未识别的取值 =
`E_INVALID_ARG`（参数非法，零原生调用）。

**行为**：

- `ui-screenshot` **全 C++ 侧完成**：ImGui 绘制数据经既有镜像入口
  `IMGUIContext::Draw(GPUGraph*, ImageHandle captureTarget)` 额外提交一张捕获 RT（**无请求帧不执行**，
  零常态开销）→ C++ Readback（present 证明同款同步模式）→ WIC 编码 PNG → 落盘
  `<统一临时根>\agent-shots\<时间戳>.png`；C# 只把 `{path, width, height}` 回传。绑定面零扩展
  （C# 侧没有 Readback，捕获/编码/落盘都不经绑定）。目标窗口**最小化**时回 `E_AGENT_MINIMIZED`
  （帧循环照跑但绘制被跳过、捕获无内容；MUST NOT 回空图或旧图）。
- `ui-action` **不经 OS 输入**：`select-tab` 在 `IMGUIContext::UpdateDockingFrame` 的 `NewFrame` 之前
  的注入点用 `ImGuiIO::AddMousePosEvent` / `AddMouseButtonEvent` 注入点击；`page-eval` 走 CEF 的
  `Runtime.evaluate`（`returnByValue=true`）。注入是进程内 io 事件，**不改 OS 键态**（`CefPanelHost.PumpInput`
  读 OS 真值，注入不触发页面转发）。agent 驱动期间用户不操作鼠标（混合场景语义未定义）。
  MUST NOT 合成 OS 输入（`SendInput` / `mouse_event`）。
- `ui-query` 回**分组 JSON**：`cpp` 组 = 窗矩形 / dock 节点 ID / 页签选中（字段名保留 C++ 读数原命名，
  即 `shell_winrect_*` / `shell_windocked_*` / `shell_dock_node_*` / `shell_dock_tab_*`）；`shell` 组 =
  壳状态（`cef_tab_visible` 等，字段名保留 C# 读数原命名）；`page` 组 = 页面 DOM 摘要。三套来源格式各异，
  **不强行同名**。**同 tick 对账**：响应 `tick` = 壳帧号；该 tick 的 C++ 读数块（以 `agent_tick=<tick>`
  起、`agent_block_end` 止，追加在 `CASCADED_EDITOR_READINGS_FILE` 指向的读数文件里）中的同名键
  MUST 与 `cpp` 组一致。

**示例**：

```json
C→S  {"type":"command","requestId":21,"command":"ui-screenshot","args":{"target":"panel:资产浏览器"}}
S→C  {"type":"result","requestId":21,"ok":true,"value":{"path":"E:\\Projects\\CascadedEngine\\tmp\\agent-shots\\20261205-153000-123.png","width":480,"height":240}}
C→S  {"type":"command","requestId":22,"command":"ui-action","args":{"target":"Console"}}
S→C  {"type":"result","requestId":22,"ok":true,"value":{"action":"select-tab","window":"Console","selected":"Console","result":null}}
```


### 2.9 项目资产创建、管理与选择

可选布尔字段 `welcome.assetAuthoring` 为 true 时才启用非对象命令 `asset-authoring`。无能力时不显示创建/重命名/删除入口且直发命令失败。协议版本仍为 1，`list-assets` 的 `assets` 仍只给 `path` 和 `kind`（并加法附 `directories`）。按 requestId 配对，args 的 action 和下列文本字段均为字符串，形状错误为 E_BAD_MESSAGE。

| action | 其余 args | result.value |
|---|---|---|
| catalog | 可选 paths 字符串数组，用于分类已列出的源 | generation 为当前声明代次的字符串。items 数组列全部可创建类型（统一聚合内置 `builtin`、项目声明 `[GameAsset]` `declared` 与扩展注册 `custom`），逐项提供 `typeId`、整数 `version`、`extension`、`menu`、`icon` 及可选 `category`、`defaultName`、`isDirectory`、`source`（`"builtin" \| "declared" \| "custom"`）。可选 `extensions` 数组列出所有可检查后缀，包含未声明菜单的类型，缺省回退至 items 的后缀。`labels` 按源 path 映射到文件头匹配的 `typeId` |
| create | generation、typeId、directory（空串为内容根）、name（无后缀叶名） | `path` 为新建源或目录的相对路径。试玩期间只读，新建返回 `E_ASSET_AUTHORING`，不写源、产物或登记 |
| select | generation、path、sequence（连接内递增的正整数） | `path`、`typeId`、`sequence` |
| drag | path、gesture、generation、可选 ticket | 仅 `welcome.assetDrag` 为 true 时启用。按下时提交本连接递增的十进制 gesture，宿主返回一次性 ticket，越过拖动阈值后相同手势带回 ticket 确认。未开启、非活跃按压、失效或重放返回 `E_ASSET_AUTHORING` |
| rename | path（内容根相对路径）、newName（同目录新名称，不含路径分隔符） | `path` 为重命名后的新相对路径。试玩期间、越界、含符号链接、虚拟/构建条目、重名冲突或当前已打开场景（及其父目录）一律返回 `E_ASSET_AUTHORING` |
| move | path（内容根相对路径）、directory（目标目录相对路径，空串表示内容根） | `path` 为移动后的新相对路径（同步联动旁路 `.meta` 保留稳定 GUID）。试玩期间、越界、目录自嵌、含符号链接、虚拟/构建条目、重名冲突或当前已打开场景（及其父目录）一律返回 `E_ASSET_AUTHORING` |
| delete | path（内容根相对路径） | `path` 为已删除的相对路径。试玩期间、越界、含符号链接（含目录子树内 junction）、虚拟/构建条目或当前已打开场景（及其父目录）一律返回 `E_ASSET_AUTHORING` |
| reveal | path（内容根相对路径） | `path`（规范绝对路径）、`revealed`（布尔值；仅在非静默交互桌面下调系统资源管理器定位，静默/测试模式下返回 `revealed: false` 且不弹窗） |
| reimport-artifact | path（相对源路径或导入产物路径） | `path`、`message`。试玩期间或无源只读产物拒绝返回 `E_ASSET_AUTHORING`（无源不写盘并给出拉源指引）；本地含源时入队后台重导器异步执行，完成后经主线程 `AssetHotReloadHub` 与 `assets-changed` 刷新详情与缩略图 |
| sync-artifact | path（相对产物路径或源路径）、可选 `force`（bool） | `path`、`message`。试玩期间或未登记路径返回 `E_ASSET_AUTHORING`；后台异步从 DDC 拉取验签并水合到 `CAAssets/`（不阻塞主线程），完成后推 `assets-changed` 刷新选中详情与缩略图 |

drag 的应答不提交文档。宿主将手势绑定到原连接、源键、声明和项目、目标以及嵌入视图当前按压。跨面板移动不触发文件单击，必须在同次按压的释放位置命中有效字段才提交。取消、失焦、切换目标或提前释放作废。

所有源键均相对 CAResources，以 / 分段。菜单与文件类型由当版声明确定，禁止提交任意扩展名。创建后刷新列表，只有用户未改选时自动选中新资产。选择不写入磁盘、场景或资产登记。重复点击同一资产也向 Inspector 发送新的选择请求。未知类型、版本不符等错误保留原错误响应并在 Inspector 显示只读原因。迟到结果按请求和当前选择丢弃。

## 3. 错误码

| 码 | 触发条件 | 是否入引擎队列 |
|---|---|---|
| `E_PROTOCOL_VERSION` | `hello.protocolVersion` 不是 1（缺失按 0 处理）。服务端发失败 `result`（`requestId = 0`）后**关闭连接** | 否 |
| `E_UNKNOWN_OBJECT` | `objectId` 从未存在过 | 否（零原生调用） |
| `E_OBJECT_INVALIDATED` | `objectId` 曾存在、现已失效 | 否（零原生调用） |
| `E_INVALID_ARG` | 参数非法：`set-size` 的宽或高 ≤ 0、宽 ≤ 面板宽、类型不是整数；`set-title` 的 `title` 不是字符串 | 否（零原生调用） |
| `E_UNDO_EMPTY` | `undo` 时该对象撤销槽为空 | 否（零原生调用） |
| `E_BAD_MESSAGE` | 形状错误：不是 JSON 对象、缺 `type`、未知 `type`、缺 `requestId`、未知 `command`、缺必需 `objectId`、`args` 形状不符 | 否（零原生调用） |
| `E_ASSET_ROOT` | 资产根 / 内容根不可用：资源注册表门面未绑定、资源根路径为空串、资源根目录不存在、工程根不可用、**内容根 `CAResources` 不存在**、枚举 IO 错误、门面底层抛错（错误码 1014）；或 shLib 源映射失败（字节提取条数与声明不符）。`message` 必须点名是哪一种原因 | 是（`list-assets` 的枚举在引擎主线程命令执行内完成；错误在该 `requestId` 的结果里回） |
| `E_ASSET_DETAILS` | `asset-details` 无法回答：`args` 里的 `path` / `kind` 缺失或不是非空字符串、路径非法（绝对路径 / 含 `..` 段）、路径不存在、内容根不可用、没有提供者能回答该条目。`message` 必须点名是哪一种原因 | 是（详情查询在引擎主线程命令执行内完成；错误在该 `requestId` 的结果里回） |
| `E_ASSET_AUTHORING` | 未开放、试玩期间新建、声明已换代、选择过期、路径或内容不合法、提交失败 | 是 |
| `E_SCENE_EDIT` | 场景编辑不可用、源或产物无效、文档已切换或操作失败 | 是（执行场景操作时按 requestId 返回） |
| `E_AGENT_DISABLED` | agent 命令不可用：门控 `CASCADED_EDITOR_AGENT` 未开（`message` 点名门控名）；或该进程没有 ImGui 门控帧宿主（C++ agent 侧未就绪）；或请求在超时内没有应答。`message` 必须点名是哪一种原因。**关闭时三条 agent 命令零原生调用** | 否（门控判断在主线程命令执行前，零原生调用） |
| `E_AGENT_MINIMIZED` | `ui-screenshot` 时目标窗口最小化：帧循环照跑但 ImGui 视口 `IsMinimized` 使绘制跳过、捕获 pass 无内容。`message` 点名「最小化」。MUST NOT 回空图或旧图 | 是（截图请求在主线程命令执行内受理；错误在该 `requestId` 的结果里回） |

约定：

- **握手错误**与**无法解析出 `requestId` 的错误**用 `requestId = 0` 回 `result`（0 保留给这类错误；
  客户端分配的 `requestId` 应 ≥ 1）。
- 形状错误在任何引擎调用之前判定：被 `E_BAD_MESSAGE` / `E_INVALID_ARG` / `E_UNKNOWN_OBJECT` /
  `E_OBJECT_INVALIDATED` 拒绝的命令，引擎绑定调用次数增量为 **0**（原生调用计数器读数为判据）。
- `E_ASSET_ROOT` 的错误**必须在处理内产生并回到该 `requestId`**：不许让枚举异常穿出到引擎外侧的
  兜底捕获（那会让客户端收不到任何 `result` 而静默挂起）。
- 同一连接内错误不关闭连接（`E_PROTOCOL_VERSION` 与二进制帧除外）。

## 4. 对象与撤销语义

- 编号：从 1 开始的单调递增整数，**不复用**；服务创建的目标窗口登记为编号 1。壳/面板不是可编辑对象。
- 失效触发：目标窗口 close 回调，或执行命令前发现租约已失效。失效立即移出注册表并向所有已连接
  客户端广播一次 `object-invalidated`。
- 撤销槽：每对象**单层**。`set-title` / `set-size` 成功执行时记录（命令, 旧值），`undo` 取槽重放旧值
  （走同一执行路径、产生 `object-changed`）并清槽。撤销非 `set-*` 的外部变化（例如窗口尺寸回调）不在
  v1 范围内；`undo` 只重放最近一次由命令成功写入的值。
- 对象失效后：`undo` 回 `E_OBJECT_INVALIDATED`，零原生调用。

## 5. 与面板 UI 的对应

**右侧对象检查器**（`index.html` + `main.ts`）的控件与命令一一对应：连接状态 → `hello`/`welcome`；
标题编辑+应用 → `set-title`；宽高编辑+应用 → `set-size`；撤销按钮 → `undo`；事件日志 → `event`；
失效横幅 → `object-invalidated`（此后禁用输入）。面板启动时先发 `hello`，用 `welcome.objects` 渲染初值。

**底部通栏资产浏览器 dock**（`assets.html` + `assets.ts`，editor-asset-browser）：这是**独立面板单元**
——底部通栏的第二块 WebView2 由编辑器服务的第二个控制器加载，与右侧对象检查器分离（仍同一个原生壳
窗口）。dock 内标题 + **源文件文件夹树**（unified-content-resource-model D5：从 `list-assets` 的扁平条目
按 `path` 的 `/` 派生可展开文件夹 —— 目录是节点、源文件是叶子；产物 `kind` 不渲染）→ `list-assets`
（叶子只有 `path` + `kind` 两个字段，另显示「共 N 条」）；点**刷新**按钮 → 重发 `list-assets` 重拉；
收到 `assets-changed` 事件 → 重发 `list-assets` 重拉（事件只提示有变化，条目本体靠重拉取）；空内容根
（`assets` 为空数组）→ dock 显示空态文案，不是报错；`E_ASSET_ROOT` → dock 显示错误码与该消息并保留
树外的错误提示（不得显示成空列表）。dock 高由 `CASCADED_EDITOR_DOCK_HEIGHT` 配置（默认 240，运行期固定）。

**选中与详情（asset-browser-v2）**：单击树条目选中（该行 `data-selected="1"`，再点其它行切换）；选中后
详情区按需发 `asset-details`（请求带条目的 `path` + `kind`），显示文件类的大小/修改时间/存在性，或
`shader-module` 的所属库/源路径/源存在性。异步失败（WS 断开 / 发送失败 / 错误响应）必须在详情区显示
显式错误文案（「连接已断开」/「获取详情失败：<错误码>」），**不得**永停「加载中」；过期响应按 `path`
对账丢弃（以当前选中条目为准）。刷新后选中路径仍在则保留、不在则清空详情区。

**过滤（asset-browser-v2，纯前端）**：页头过滤输入框按 `path` 子串过滤（大小写不敏感）；命中叶子与其
祖先目录保留，未命中子树隐藏；过滤激活时命中叶子的祖先目录**视觉强制展开**（不改折叠记忆，清空后
还原）；计数文本为「命中 X / 共 N 条」，无过滤时为「共 N 条」，命中 0 时显示专用文案「无命中」；过滤中
收到 `assets-changed` 或点刷新后重渲染，**重放当前过滤串**并重算计数。

**DOM 契约（测试 oracle 依赖，前端 MUST 保持）**：选中行 `.tree-file[data-selected="1"]`；每个树条目行
`.tree-file` 带 `data-path`（= 条目的完整 path）；详情区 `#asset-details`（`data-path` 属性 = 当前选中
条目的 path，文本内容为详情或错误文案）；计数 `#asset-count`；过滤输入 `#asset-filter`。库目录节点由
路径前缀派生（`li.tree-dir > details > summary`），**`<库名>.shLib` 目录默认折叠**（展开后见
`shader-module` 子行；默认折叠是前端行为，服务端不产库文件条目）。

**握手测试门控 `assetV2`（仅测试用，生产前端忽略）**：资产页 URL 查询参数 `?assetV2=off-selection` /
`off-filter` / `off-modules` 逐特性禁用对应前端行为（选中 / 过滤 / 模块条目渲染），用于构造红态；
不设或其它值 = 全部启用。它不进 WebSocket 消息、不影响服务端；生产前端不读该参数时行为不变。

**前端按 `kind` 显示中文种类名**（editor-code-source-display）：源种类 `shader-source`→「着色器源文件」、
`csharp-source`→「C# 源文件」；`shader-source-missing` 显示「着色器源文件（源文件缺失）」；`source-omitted`
条目显示「生成绑定源（已略去）」并给出取回目录；`shader-module` 显示「着色器模块」；其它种类原样显示。
**路径基准只有一套**（相对内容根，见 2.6；`shader-module` 的虚拟路径只作分组/查询键），前端不再按
`kind` 区分基准。工程根由 `CASCADED_EDITOR_PROJECT_ROOT` 覆盖（默认资源根的上级），
内容根 = 工程根下的 `CAResources`；源显示开关 `CASCADED_EDITOR_SOURCE_DISPLAY`（默认 on，`off` 时不注册
源显示提供者：不读 shLib、不产 `shader-source-missing` / `shader-module` / `source-omitted` 条目）。

## 6. 示例往返

```text
C→S  {"type":"hello","protocolVersion":1}
S→C  {"type":"welcome","protocolVersion":1,"objects":[{"id":1,"title":"编辑器窗口","width":1280,"height":720}]}
C→S  {"type":"command","requestId":1,"command":"set-title","objectId":1,"args":{"title":"场景视图"}}
S→C  {"type":"event","event":"object-changed","objectId":1,"fields":{"title":"场景视图"}}
S→C  {"type":"result","requestId":1,"ok":true,"value":{"object":{"id":1,"title":"场景视图","width":1280,"height":720}}}
C→S  {"type":"command","requestId":2,"command":"undo","objectId":1}
S→C  {"type":"result","requestId":2,"ok":true,"value":{"object":{"id":1,"title":"编辑器窗口","width":1280,"height":720}}}
C→S  {"type":"command","requestId":3,"command":"undo","objectId":1}
S→C  {"type":"result","requestId":3,"ok":false,"error":{"code":"E_UNDO_EMPTY","message":"对象 1 的撤销槽为空"}}
```

事件与结果的先后不保证固定（实现按"先执行、后回结果"的顺序发送，事件可能在结果之前到达同一连接）；
客户端以 `requestId` 配对结果、以事件更新显示。

## 7. 渲染原型通道（editor-web-render-spike，复用本协议的同一条 WebSocket）

渲染原型页（`spike.html` + `spike.ts`）与 C++ 驱动共用编辑器服务的 `/ws`：**帧从 C++ 驱动进、经服务转发
给原型页；原型页的对账数据回服务**。三类消息都带 `type`、都不占 `requestId`（不是命令，执行语义不在
主线程命令表里；转发与对账在服务的主线程 Tick 内做）。只有 `CASCADED_EDITOR_SPIKE=web-render` 门控开启时
才接受这三类消息；门控关闭时按 `E_BAD_MESSAGE`（未知消息类型）处理，既有面板行为不变。

### 7.1 C→S `spike-hello`（原型页就绪）

```json
{ "type": "spike-hello", "webgpu": 1, "userAgent": "Mozilla/5.0 ..." }
```

原型页收到 `welcome` 后立即发一次。服务收到后把 `spikePage=1` 写进读数行 —— C++ 驱动据此判断"页面已就绪，
可以开始推帧"，避免把最早几帧推给一个还没连上的页面。

### 7.2 C→S `spike-frame`（原生帧，服务转发给原型页）

```json
{ "type": "spike-frame", "frame": 1, "width": 256, "height": 256, "path": "cpu-readback",
  "hash": "1a2b3c4d", "pixels": "<RGBA8 紧凑字节的 base64>",
  "samples": [ { "name": "bg", "r": 0, "g": 255, "b": 0, "a": 255 },
               { "name": "center", "r": 255, "g": 0, "b": 0, "a": 255 } ] }
```

- `pixels` 是 C++ 从共享纹理读回的 RGBA8 紧凑字节（256×256×4 = 262144 字节 → base64 349528 字符）。
- `hash` 是 C++ 对同一份字节算的整图哈希（FNV-1a 32 位，逐字节，8 位小写十六进制）；原型页用同一算法
  对 `getImageData` 结果算一次，服务端比对两者。
- `samples` 是 C++ 在同一份读回字节上取的采样点（与回传的七点同名同坐标）；服务端逐点比对网页回传值。
- 服务收到后**转发给除发送者以外的所有已连接客户端**（即原型页），并登记"帧 N 的原生哈希 + 采样 +
  6000ms 回传截止时间"。

### 7.3 C→S `spike-report`（原型页对账数据）

```json
{ "type": "spike-report", "frame": 1, "width": 256, "height": 256,
  "canvasWidth": 256, "canvasHeight": 256,
  "rectX": 16, "rectY": 178, "rectWidth": 256, "rectHeight": 256,
  "visibility": "visible", "display": "block",
  "hash": "1a2b3c4d", "hashAlgorithm": "fnv1a32", "webgpu": 1, "devicePixelRatio": 1,
  "samples": [ { "name": "bg", "x": 20, "y": 20, "r": 0, "g": 255, "b": 0, "a": 255 },
               { "name": "center", "x": 128, "y": 128, "r": 255, "g": 0, "b": 0, "a": 255 } ] }
```

- `samples` 至少含 `bg` / `bg2` / `center` / `corner-tl` / `corner-tr` / `corner-bl` / `corner-br` 七点
  （位置与 C++ 侧采样表逐点一致）。
- `canvasWidth` / `canvasHeight` 是 canvas 的**像素**尺寸；`rect*` 来自 `getBoundingClientRect`；
  `visibility` 是 `document.visibilityState`；`display` 是 canvas 的 computed `display`。
  这三类读数缺一项，隐藏画布（display:none / 0 尺寸）这类显示红态就无法判红。

### 7.4 失败码与超时

| 码 | 触发 |
|---|---|
| `E_WEBCANVAS_MISMATCH` | 同帧对账不一致：帧序号 / 整图哈希 / 任一点采样 / `hashAlgorithm` 不符 |
| `E_WEBCANVAS_DISPLAY` | 显示类读数不合法：canvas 像素尺寸不是 256×256、`rectWidth`/`rectHeight` ≤ 0、`display=none`、`visibility=hidden` |
| `E_WEBCANVAS_NOLINE` | 收到帧后 6000ms 内没有收到同帧号的 `spike-report`（断链 / 缺回传） |

超时 6000ms 取既有先例（`Test/GPUBackendTester/Main.cpp` 的 6000ms 帧等待）。

### 场景资产操作

握手的 `welcome.sceneEditing` 为 true 时，资产详情页与右键菜单对 `.scene` 提供打开（`open`）与实例化到当前场景（`instantiate-scene`，统一 `.scene` 子场景嵌套模型），对 `.obj` 提供添加网格（`add-mesh`）。
非对象命令 `scene-asset-action` 接受 `args.action`（`open`、`add-mesh` 或 `instantiate-scene`）和内容根相对的 `args.path`。
成功按 requestId 返回 `value.message`。打开动作遇到脏文档时，用户在确认对话框决定是否保存后继续；`instantiate-scene` 将目标 `.scene` 作为子场景实例化进当前已打开场景（自动分配新实体 ID、重映射内部引用并检测自嵌套/间接循环引用），标脏当前文档并选中新实例化根实体。
服务未启用、未打开当前场景、试玩期间、路径无效、缺少网格产物、检测到循环子场景引用或排队期间文档已切换时返回 `E_SCENE_EDIT`；参数形状错误返回 `E_BAD_MESSAGE`。
