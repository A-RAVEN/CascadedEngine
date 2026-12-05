# design：资产管理器完善（对抗验证一轮修订版）

## D1 选中与详情

- **选中态在前端**（assets.ts）：单击 `.tree-file` 行 → 该行加 `data-selected="1"` 高亮（再点其它行切换）；刷新后路径仍在则保留、不在则清并清空详情区。
- **详情按需拉取**：新协议命令 `asset-details`，请求 `{path, kind}`（**kind 必带**——virtual 模块路径与真实文件无法靠路径形态可靠区分，对抗验证影响-004）；响应 `{path, kind, exists, sizeBytes?, modifiedUtc?, library?, sourcePath?, sourceExists?}`。不存在/非法 → 错误码 `E_ASSET_DETAILS`（封闭枚举加法）。
- **详情走通用提供者接口**（用户 2026-12-04 重申原始要求「每个资产类型都能决定如何展示自己的资源，要做成通用接口」）：`IDisplayProvider` 扩详情方法（`DescribeDetails(path)` → 详情记录），`asset-details` 后端**只做路由**（按 kind 找注册提供者、转发、形状校验），MUST NOT 出现按 kind 的分派开关；文件类提供者答 stat（大小/修改时间/存在性），shader 提供者答库内查询（library/sourcePath/sourceExists）。**设计目标与验收判据：新增一种资产类型 = 新写一个提供者 + 注册一行，前端与后端路由零改动**（C# 程序集展开等后续类型照此办理）。
- **失败态**（影响-004）：WS 断开/发送失败/收到错误码 → 详情区显式文案（「连接已断开」/「获取详情失败：<错误码>」），不永卡「加载中」；不新设超时数字（沿用既有 WS 生命周期，断开即错误态）。
- **过期丢弃**：按 path 对账，非当前选中的响应丢弃。
- `AssetEntry` 维持 `{path, kind}` 两字段（用户极简裁定：详情不进列表载荷）。

## D2 搜索/过滤（纯前端）

- 页头输入框；子串过滤（`toLowerCase().includes`）。
- **折叠×过滤规则**（影响-004 裁定）：过滤激活时命中叶子的祖先目录**视觉强制展开**（不改折叠记忆），清空后还原折叠态。
- 计数文本「命中 X / 共 N 条」；**命中 0 用专用文案「无命中」**，不复用空根文案。
- 过滤中收到 `assets-changed`/点刷新：重渲染后**重放当前过滤串**并重算计数。

## D3 shLib 程序集展开（纯加法模型，存在-001/002、影响-002 重做）

事实（对抗验证实测）：`.slang` 是内容根真实文件，由文件枚举直产平铺 `shader-source` 条目——「停平铺」既实现不了也不该做（浏览器显示真实文件是既有原则）。

- **平铺源条目与缺源条目一律不动**（editor-code-source-display 行为零变化）。
- 提供者**新增**模块条目：每个 shLib 的每个编译模块产 `{path: "<库文件名>/<源路径>", kind: "shader-module"}`（两库各 16 → 共 32 条）；**不产库文件条目**——前端树按 path 前缀派生，`<库文件名>` 目录节点自然出现、自然可展开（避开「同名文件行+目录不合并」坑，存在-002）。
- **虚拟路径基准入协议**（影响-002）：`shader-module` 的 path 是虚拟路径 = 库文件名（资源根下的文件名，无目录）+ `/` + 源路径（工程根相对，与源种类同基准），仅作树分组与 `asset-details` 查询键，不对应磁盘文件——写进 PROTOCOL.md 路径基准段（与既有「按种类区分基准」裁定同节）。
- 重复是语义不是冗余：`Shaders/X.slang`（文件存在）与 `VulkanShaderLibrary.shLib/Shaders/X.slang`（编译进了该库）是两个事实。
- 前端配套（影响-003）：`PRODUCT_KINDS` 放行 `shader-module`、`KIND_LABELS` 加「着色器模块」标签。
- 计数变化：服务端条目 30 → 62（+32 模块）；受影响的写死断言**逐处点名**见 tasks 3.1。

## D4 oracle 契约与红态（验收-001/002/003 修订）

- **DOM 契约钉死**：选中行 `.tree-file[data-selected="1"]`；详情区 `#asset-details`（`data-path` 属性 + 文本内容）；计数 `#asset-count`（「命中 X / 共 N 条」/「共 N 条」/「无命中」）。oracle = 既有 CDP `Runtime.evaluate` 链（CefPanelHost/CefCdpClient 先例）。
- **独立计算方**：命中数期望值由**测试侧**从全量路径集（list-assets 响应）按同一规则（小写子串）计算，不读前端计数文本（防自报）。
- **模块数读数出口**：后端 WriteBlock 增读数键 `asset_modules_vulkan`/`asset_modules_d3d12`（提取链读数）；测试断言 DOM 子行数 == 读数键。
- **红态构造**（逐断言）：握手参数下发放逐特性禁用 `assetV2=off-selection|off-filter|off-modules`（测试门控，PROTOCOL 握手字段加法、文档化）——门控开 + 断言特性在 → 必红；`asset-details` 非法路径 → `E_ASSET_DETAILS`（断言错误码）。
- **过期丢弃构造**（验收-004）：单次 `Runtime.evaluate` 同步点击两行 + `MutationObserver` 记录详情区文本序列 2 秒 → 断言末值=第二条目、且第一条目详情文本不出现在第二条之后。

## D5 MODIFIED 落点（存在-003/影响-001）

生效规范 `editor-asset-browser` 的「协议加法必须以 PROTOCOL.md 为唯一事实源且三处镜像一致」Requirement 整条替换：命令集六条→七条（+`asset-details`）、错误码七条→八条（+`E_ASSET_DETAILS`）、路径基准段补 `shader-module` 虚拟路径规则；镜像 Scenario 同步。`editor-code-source-display` **不动**（纯加法模型下其行为零变化——这正是选纯加法的原因）。

## D6 风险

- 三侧镜像漏一侧=握手漂移：tasks 1.1 的 grep 判据写死命令与期望命中数。
- 模块条目使树变大（62 条）：过滤（D2）正是配套解。
- 测试门控字段是协议握手加法：仅测试用，文档标注「生产前端忽略」。
