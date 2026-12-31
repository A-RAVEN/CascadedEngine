# editor-asset-browser

## Purpose

编辑器使用独立的底部资产浏览器展示内容根中的源文件，按类型提供详情和受控的场景与项目资产操作。枚举保持只读，宿主管理新建与登记，协议定义与两端镜像一致，失败原因在界面可见。
## Requirements
### Requirement: 资产浏览器必须是底部通栏独立 dock 浏览资源根下的 ② 阶段文件

底部资产浏览器 MUST 保持 `AssetEntry` 极简 `{ path, kind }` 两字段契约与既有无清单工程 100% 一致的列表输出（产物按 kind 隐藏、`.meta` 隐藏、未知后缀落 `file`）。在合法稀疏无源工程（存在 `CAAssets/` + `EditorProject.json`/`AssetArtifacts.json`）中，`TryResolveContentRoot` MUST 允许 `CAResources/` 缺失（同时保持无效空根仍返回 `E_ASSET_ROOT`）；对 `AssetArtifacts.json` 已登记但本地缺失源文件的导入产物（统一覆盖 `.tex`/`.mesh`/`.aud` 及自定义导入产物），资产浏览器 MUST 在列表中以只读产物种类（`texture-artifact`/`mesh-artifact`/`audio-artifact`/`artifact-readonly`）投影可见条目（含本地尚未水合的占位条目）并补齐其父目录。

#### Scenario: 无清单既有工程零回归，稀疏无源产物统一可见
- **WHEN** ① 对无 `AssetArtifacts.json` 的普通工程发 `list-assets`；② 对含 `AssetArtifacts.json` 但移除 `CAResources/` 源文件的稀疏工程发 `list-assets`
- **THEN** ① 输出与既有 `TestEditorAssetBrowser` / `TestCodeSourceDisplay` / `TestUnifiedContentModel` 100% 一致；② 稀疏工程返回仅含 `{ path, kind }` 的只读产物条目（涵盖 `.tex`/`.mesh`/`.aud`），不因缺 `CAResources/` 报 `E_ASSET_ROOT`

### Requirement: 协议加法必须以 PROTOCOL.md 为唯一事实源且三处镜像一致

`Scripting/Managed/Editor/PROTOCOL.md`、`EditorProtocol.cs` 与 `EditorWeb/src/protocol.ts` MUST 保持三端逐字一致且协议版本维持 `1`。在既有十二条命令与错误码不变的基础上：
1. `asset-details` 纯加法扩展可选字段 `assetGuid`、`sourceState`（`with-source` | `product-only` | `product-missing`）、`cacheStatus`（`unknown` | `hit` | `miss` | `unavailable`）、`productPath`、`productExists`、`importHash`、`importerId`、`readOnlyHint`；对于 `AssetArtifacts.json` 验证登记但磁盘尚未水合的条目允许返回 `exists: false`（`sourceState: "product-missing"`），而未登记的不存在/非法路径仍 MUST 返回 `E_ASSET_DETAILS`；
2. `asset-authoring` 白名单扩展 `reimport-artifact`（无源拒写并返拉源提示，有源后台异步重导）与 `sync-artifact`（后台异步从 DDC 拉取验签并在主线程安全帧边界触发 `assets-changed` 刷新同路径详情与缩略图）；
3. `scene-asset-action` 的 `add-mesh` 除 `.obj`（走源根）外同时支持无源 `.mesh`（走有效资产根并双写 `MeshGuid`）；
4. 前端 `#asset-details` 第一项 `<dd>` MUST 严格维持 `details.path`。

#### Scenario: 详情状态、只读重导拦截、异步缓存拉取同路径刷新与无源 `.mesh` 添加场景
- **WHEN** 在资产浏览器依次对 `with-source`、`product-only`、`product-missing` 三类条目请求 `asset-details`，对 `product-only` 发 `reimport-artifact`，对 `product-missing` 发 `sync-artifact`，并对 `product-only` `.mesh` 发 `scene-asset-action: add-mesh`
- **THEN** ① `#asset-details` 首项 `<dd>` 保持 `details.path` 并准确显示源-产状态；② `reimport-artifact` 对只读产物返回 `E_ASSET_AUTHORING` 拉源提示且零改盘；③ `sync-artifact` 异步水合后推送 `assets-changed` 刷新为 `product-only`；④ `.mesh` `add-mesh` 在场景创建带 `MeshGuid` 的实体并支持撤销；⑤ 未登记不存在路径的 `asset-details` 仍返回 `E_ASSET_DETAILS`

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

MUST 保持 `TestEditorAssetBrowser`、`TestEditorImGuiShell`、`TestCefWebPanel`、`TestEditorAgentControl` 双后端全绿，并确保双栏 Unity 风格前端保留 `#asset-tree`、`details[data-path]`、`.tree-file[data-path][data-kind][data-selected="1"]`、`#asset-filter`、`#asset-count`、`#asset-details`、`#refresh-assets` 等稳定 DOM 契约。MUST 通过真实桌面高分辨率截图人工目检核对底部 Unity 风格双栏资产浏览器（左栏目录树、右栏矢量图标网格/列表视图、面包屑工具栏及右键 `Create` 菜单）排版清晰无裁切无重叠。既有绑定产物 MUST 逐字节不变（本批不碰生成器/原生接口）。

#### Scenario: 用例清单与读回

- **WHEN** 跑 `GPUBackendTester.exe --list` 与双后端 `TestEditorAssetBrowser`、`TestCefWebPanel`、`TestEditorImGuiShell`、`TestEditorAgentControl`
- **THEN** 全部用例 MUST 通过；`list-assets` 条目与预置文件逐条一致、刷新新增可见、空根空态正常

#### Scenario: Unity 风格双栏与右键菜单真桌面视觉验收

- **WHEN** 在真实桌面下通过 `Tools/check_editor_launcher.py --interactive` 打开 `Samples/PhysicsSandbox3D` 并截取默认 `1280x720`、最大化 `2560x1511` 及打开右键/新建菜单状态的高分辨率截图，经多模态读图人工目检
- **THEN** 截图 MUST 清晰呈现 Unity 风格左栏目录树与右栏带矢量图标的内容网格、面包屑工具栏与 `+ 新建` / 过滤 / 视图切换控件，无文字重叠或菜单越界裁切

#### Scenario: 空根空态与刷新可见（视觉）

- **WHEN** 交互资源根覆盖开关 `CASCADED_EDITOR_ASSET_ROOT` 指向临时空目录打开编辑器；及向临时根新增一个数据型文件后点 `#refresh-assets`
- **THEN** 空根显示清晰空态文案（非错误）；刷新后列表立即出现新增条目；空根构造 MUST NOT 移动/删除用户资产文件

#### Scenario: 回归零差异

- **WHEN** 本批完成后执行双后端全量回归、`CoreTests`、`GameInputTests` 与绑定基线比对
- **THEN** 全量测试 MUST 通过，既有绑定产物与封装门禁零回归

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

