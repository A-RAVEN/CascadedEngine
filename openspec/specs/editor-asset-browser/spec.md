# editor-asset-browser

## Purpose

编辑器使用独立的底部资产浏览器展示内容根中的源文件，按类型提供详情和受控的场景与项目资产操作。枚举保持只读，宿主管理新建与登记，协议定义与两端镜像一致，失败原因在界面可见。
## Requirements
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

### Requirement: 显示提供者必须资产中心且按种类注册，核心资源接口不动

MUST 有 `IDisplayProvider`（C# 编辑器侧）+ 注册表 + 默认提供者（一文件一条目）。注册表 MUST 支持**按种类**与**按种类+路径**两种注册（`Register(kind, provider)` 与 `Register(kind, path, provider)`，path 空＝种类默认）；`Resolve(kind, path)` MUST 先精确 (kind,path)、落回种类默认、再落默认提供者。接口输入 MUST 是资产标识（资产中心），输出 MUST 是显示条目（**path+kind 两字段**）。**提供者 MUST 纯投影**：不碰文件系统、不调门面（IO 由主线程命令做完填进 AssetContext，含源文件信息 SourceFiles）。显示逻辑 MUST NOT 加到 `IResource` 核心反向接口上。种类映射 MUST 覆盖已知扩展名（.shLib/.tex/.mesh/.res），未知扩展名 MUST 落默认种类而非报错。`EnumerateAssets` MUST 整合资产根文件枚举条目与注册显示资源条目，按 path 去重、按 path 序数排序；list-assets 两字段形状与 assets-changed 协议 MUST 不变。

#### Scenario: 默认提供者一文件一条目

- **WHEN** 经默认提供者描述一个文件资产
- **THEN** MUST 产出恰好一个条目（path+kind），path MUST 等于相对路径

#### Scenario: 核心接口零改动

- **WHEN** 核对本批改动面
- **THEN** `IResource.h` / `IResourceFactory.h` / 门面头 MUST 无改动；显示提供者 MUST 只在编辑器侧（Scripting/Managed/Editor/）

#### Scenario: 注册键按种类加路径

- **WHEN** 对 (kind, path) 注册提供者后 Resolve(kind, path) 与 Resolve(kind, 其它 path)
- **THEN** 精确 (kind,path) MUST 返回该提供者；其它 path MUST 落回种类默认；仅种类注册（path 空）MUST 仍兼容

#### Scenario: 提供者纯投影守契约

- **WHEN** 核对显示提供者实现
- **THEN** 提供者 MUST NOT 调 Directory/FileInfo/门面（IO 在主线程填 AssetContext.SourceFiles）；grep 提供者文件文件系统/门面调用 MUST 0

### Requirement: 资产枚举必须守线程边界且失败可见

文件枚举与门面调用 MUST 在引擎主线程的命令执行内；监听线程 MUST 只做网络 I/O 与形状校验，MUST NOT 调引擎绑定 API。门面未绑定 / 根路径非法 / 根目录不存在 MUST 显式报错（错误码 + 文本点名原因），MUST NOT 静默返回空列表冒充成功。

#### Scenario: 门面未绑显式报错

- **WHEN** 自检开关 `CASCADED_EDITOR_SELFTEST=no-facade` 跳过门面绑定后发 list-assets（运行期 CSharpHost 无条件登记门面，无开关此分支不可构造）
- **THEN** MUST 返回 E_ASSET_ROOT（文本点名门面未绑/根不可用），MUST NOT 返回 ok=true 的空列表

#### Scenario: 枚举异常显式报错不挂起

- **WHEN** 资源根指向不存在目录 / 无权限目录 / 空串 / 非法字符，或门面已绑但底层抛 1014（IResourceRegistryException），发 list-assets
- **THEN** MUST 在处理内捕获 IO 异常 / IResourceRegistryException / ArgumentException 转 E_ASSET_ROOT 回该 requestId，MUST NOT 穿出到 Host.Tick 外层 catch（那会使客户端无 result 静默挂起）

#### Scenario: 门面调用主线程归因（运行期）

- **WHEN** 执行 list-assets 命令（预置 N 个文件）
- **THEN** 命令计数 s_cmdCalls 增量 MUST = 1（GetResourceRootPath）+ N（HasResource），证明门面调用都在主线程命令上下文（每个门面调用 MUST NoteNativeCall）；监听线程路径 MUST 无门面调用（运行期读数归因，非仅代码核对）

### Requirement: 资产浏览器必须有视觉与读回验收且回归零差异

MUST 新增 tester 第 23 用例 `TestEditorAssetBrowser`（--list 22→23）：C++ 侧 WebSocket 发 list-assets 断言条目与真实文件一致 + 刷新可见新增 + 空根空态。MUST 有真实打开界面的截图 + 主循环 read_image 核对底部通栏资产浏览器 dock 渲染（编辑器任务硬要求，无截图无条件不通过）。既有 22 用例 + CoreTests MUST 全绿；绑定产物 MUST 逐字节不变（本批不碰生成器/原生接口）。**代码型源显示的视觉验收在 editor-code-source-display（TestCodeSourceDisplay 钉死临时夹具）**；本要求的视觉夹具用**探针 shLib（ShaderLibraries/Browser.shLib，落默认仍显）+ 数据型探针资产**，不依赖真实 shLib 显隐。

#### Scenario: 用例清单与读回

- **WHEN** 跑 `GPUBackendTester.exe --list` 与 TestEditorAssetBrowser
- **THEN** MUST 列含 TestEditorAssetBrowser；用例 MUST 断言 list-assets 条目与预置文件逐条一致、刷新新增可见、空根空态

#### Scenario: 截图视觉验收

- **WHEN** 交互模式真实打开编辑器界面，底部通栏资产浏览器 dock 渲染**探针夹具**（临时根：ShaderLibraries/Browser.shLib 落默认 + CSharpProbe/*.res 数据型）
- **THEN** 截图 MUST 经 read_image 核对底部 dock 可见且列出预置资产行（**两列：路径/种类，极简，无大小/时间/已注册列**；路径 MUST 含探针文件 ShaderLibraries/Browser.shLib / CSharpProbe/Contrast.res / CSharpProbe/Imported_A.res / CSharpProbe/Imported_B.res）；抓窗 MUST 用 CoreWebView2.CapturePreviewAsync 经自检钩子落盘（不依赖前景），MUST NOT 置前/最小化/移动用户窗口（AGENTS §2）；抓不到内容或缺截图或画面不符 MUST 判不通过

#### Scenario: 空根空态与刷新可见（视觉）

- **WHEN** 交互资源根覆盖开关 `CASCADED_EDITOR_ASSET_ROOT` 指向临时空目录打开编辑器；及向临时根新增一个数据型文件后点 #refresh-assets
- **THEN** 空根截图 MUST 显示空态文案（非错误）；刷新后截图 MUST 比刷新前多一行；空根构造 MUST NOT 移动/删除用户 CAAssets 文件

#### Scenario: 回归零差异

- **WHEN** 本批完成后既有 22 用例同进程顺序跑、TestEditorAssetBrowser 独立进程跑、CoreTests、绑定基线比对
- **THEN** 既有 22 用例 name+status MUST 与上批基线 report 零差异、新用例独立进程两后端 MUST 过、CoreTests MUST exit 0 且 PASSED 26 行；既有绑定产物 MUST 逐字节不变（基线 0/0/0）

### Requirement: 资产条目必须可选中并按需显示详情

资产树条目 MUST 支持单击选中（选中行带 `data-selected="1"`）；选中后详情区（`#asset-details`，带 `data-path`）MUST 经 `asset-details` 按需拉取并显示详情（文件类：大小/修改时间/存在性；`shader-module`：所属库/源路径/源存在性）。详情后端 MUST 经显示提供者接口路由（每个资产类型的提供者自己回答详情），MUST NOT 出现按种类分派的开关——新增资产类型 MUST 只需新写提供者并注册，前端与后端路由零改动。`AssetEntry` 列表载荷 MUST 维持 path+kind 两字段。不存在/非法路径 MUST 回 `E_ASSET_DETAILS`；WS 断开/发送失败/错误响应时详情区 MUST 显示显式错误文案，MUST NOT 永停「加载中」；过期响应 MUST 按 path 对账丢弃。

#### Scenario: 点击条目显示详情

- **WHEN** 真实鼠标（CEF 原生输入链）单击资产树某条目
- **THEN** 该行 `data-selected="1"`；详情区显示与后端读数一致的路径/大小/修改时间；**红态：门控 `assetV2=off-selection` 下同样点击无选中态，断言选中必须判红；`asset-details` 传不存在路径回 `E_ASSET_DETAILS`**

#### Scenario: 详情响应过期丢弃

- **WHEN** 单次 Runtime.evaluate 内同步点击两个条目并用 MutationObserver 记录详情区文本序列
- **THEN** 序列末值 MUST 为第二条目详情，且第一条目详情文本 MUST NOT 出现在第二条之后

### Requirement: 资产树必须支持路径过滤

页头 MUST 有过滤输入框：路径子串过滤（大小写不敏感）；命中叶子的祖先目录 MUST 视觉强制展开（不改折叠记忆，清空还原折叠态）；计数文本（`#asset-count`）MUST 为「命中 X / 共 N 条」；命中 0 MUST 显示专用文案「无命中」（不复用空根文案）；过滤中 assets-changed/刷新 MUST 重放过滤串并重算计数。过滤 MUST 纯前端实现。

#### Scenario: 过滤收窄与还原

- **WHEN** 过滤框输入存在串再清空
- **THEN** 输入时可见叶子数 == 测试侧按同规则对全量路径集独立计算的命中数，计数文本为「命中 X / 共 N 条」；清空后可见数还原、折叠态还原；**红态：门控 `assetV2=off-filter` 下输入不过滤，断言收窄必须判红；输入不存在串显示「无命中」**

### Requirement: shader 库模块必须以虚拟子条目可展开显示

每个 shLib 的每个编译模块 MUST 产条目 `{path: "<库文件名>/<源路径>", kind: "shader-module"}`（数据来自既有提取链，条数与库声明不符的既有显式报错保留）；MUST NOT 产库文件条目（库目录节点由前端按路径前缀派生）；平铺源条目与缺源条目行为 MUST 不变（editor-code-source-display 零变化）；同一模块在两个库 MUST 各自出现。后端 MUST 暴露每库模块数读数键（`asset_modules_vulkan`/`asset_modules_d3d12`）。前端 MUST 放行 shader-module（PRODUCT_KINDS）并配种类标签。

#### Scenario: 库目录展开见模块

- **WHEN** 资产树中展开 `VulkanShaderLibrary.shLib` 目录节点
- **THEN** 其子行数 == `asset_modules_vulkan` 读数（测试侧对账，非前端自报）；任一模块条目详情含所属库与源路径；**红态：门控 `assetV2=off-modules` 下无模块条目，断言子行数必须判红**
