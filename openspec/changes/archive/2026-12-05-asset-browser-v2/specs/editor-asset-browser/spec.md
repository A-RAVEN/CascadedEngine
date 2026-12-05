# editor-asset-browser 增量

## MODIFIED Requirements

### Requirement: 协议加法必须以 PROTOCOL.md 为唯一事实源且三处镜像一致

新增 MUST 仅为加法：命令 `list-assets`（非对象作用域）、事件 `assets-changed`（无 objectId，`fields: { added: number; removed: number }`）、类型 `AssetEntry`（**path/kind 两字段，极简**——用户裁定条目只有资源路径+资源类型，删 sizeBytes/modifiedUtc/registered/children/nodeId 强加字段）、错误码 `E_ASSET_ROOT`；asset-browser-v2 再加：命令 `asset-details`（请求 `{path, kind}`，响应 `{path, kind, exists, sizeBytes?, modifiedUtc?, library?, sourcePath?, sourceExists?}`）、错误码 `E_ASSET_DETAILS`（不存在/非法路径）、握手测试门控字段 `assetV2`（仅测试用，生产前端忽略）。MUST 先改 `Scripting/Managed/Editor/PROTOCOL.md`，再镜像 `EditorWeb/src/protocol.ts` 与 `EditorProtocol.cs`，字段名/错误码逐字一致。协议版本 MUST 保持 1。**AssetEntry 路径基准 MUST 按种类区分**：数据型种类 path=相对资源根；源种类（shader-source/csharp-source）path=相对工程根；**`shader-module` path=虚拟路径（库文件名 + `/` + 工程根相对源路径），仅作树分组与 asset-details 查询键，不对应磁盘文件**。既有五条命令/六条错误码的形状语义 MUST NOT 改动；命令集七条、事件集三条、错误码八条。

#### Scenario: 三处镜像逐字一致

- **WHEN** 核对 PROTOCOL.md / protocol.ts / EditorProtocol.cs 的 AssetEntry 字段、list-assets/assets-changed/asset-details 定义
- **THEN** 字段名与错误码 MUST 逐字一致；协议版本 MUST 均为 1；既有五条命令形状不变；命令集 MUST 为七条、错误码 MUST 为八条（含 E_ASSET_ROOT、E_ASSET_DETAILS）

#### Scenario: 源条目与虚拟模块路径基准入协议

- **WHEN** 核对 PROTOCOL.md 对源种类（shader-source/csharp-source）与 shader-module 路径基准的定义
- **THEN** MUST 写明源种类 path=相对工程根、shader-module path=虚拟路径（库文件名/工程根相对源路径，仅树分组与查询键）；三处镜像 MUST 一致；前端 MUST 按 kind 区分渲染不混基准

## ADDED Requirements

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
