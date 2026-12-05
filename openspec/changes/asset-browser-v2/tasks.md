# tasks：资产管理器完善（选中+详情 / 过滤 / shLib 展开）

## 1. 协议与后端

- [x] 1.1 协议加法 + 详情走提供者接口（design D1/D5）：PROTOCOL.md 先改——命令 `asset-details`（请求 `{path, kind}`、响应字段）、错误码 `E_ASSET_DETAILS`、握手测试门控字段 `assetV2`（off-selection|off-filter|off-modules，仅测试用）、`shader-module` 虚拟路径基准段；镜像 `protocol.ts` 与 `EditorProtocol.cs`。`IDisplayProvider` 扩 `DescribeDetails(path)`；`asset-details` 后端只做路由（按 kind 找注册提供者转发 + 形状校验），**禁止按 kind 分派开关**；文件类提供者答 stat、shader 提供者答库内查询。验收（命令写死）：`git grep -c -F "asset-details" -- Scripting/Managed/Editor/PROTOCOL.md EditorWeb/src/protocol.ts Scripting/Managed/Editor/EditorProtocol.cs` 三处各 ≥1；`git grep -c -F "E_ASSET_DETAILS" -- <同三文件>` 三处各 ≥1；`asset-details` 合法路径回详情、不存在路径回 `E_ASSET_DETAILS`（用例断言）；**通用性判据：EditorService 的 asset-details 处理路径里 grep 不到按 kind 的 switch/if 链（证据贴处理函数全文）**（evidence/1.1-*.txt）。
- [x] 1.2 模块条目（design D3 纯加法）：提供者对每库每编译模块产 `{path:"<库名>/<源路径>", kind:"shader-module"}`（平铺源/缺源条目不动、不产库文件条目）；后端读数键 `asset_modules_vulkan`/`asset_modules_d3d12` 落盘。验收：读数键=提取链读数（两库各 16，实测为准）；枚举里模块条目数=两读数之和；平铺 shader-source 与 missing 条目与改动前逐条一致（差分入证据）（evidence/1.2-*.txt）。

## 2. 前端

- [x] 2.1 选中+详情区（assets.ts，DOM 契约按 design D4）：单击 `.tree-file` → `data-selected="1"` 高亮切换；`#asset-details`（`data-path`）按需拉详情（加载中/错误文案/按 path 丢弃过期）；刷新后选中保留或清空；`PRODUCT_KINDS` 放行 shader-module、`KIND_LABELS` 加标签。验收：oracle 读 data-selected 与详情文本；门控 `off-selection` 红态（evidence/2.1-*.txt）。
- [x] 2.2 过滤框（纯前端，规则按 design D2）：祖先视觉强制展开不改折叠记忆、计数「命中 X / 共 N 条」、命中 0 专用文案「无命中」、assets-changed/刷新后重放过滤。验收：可见叶子数 == 测试侧独立计算命中数；`off-filter` 红态；不存在串→「无命中」（evidence/2.2-*.txt）。

## 3. 用例、回归与验收

- [x] 3.1 用例断言（CEF 面板链）+ 计数基线逐处更新：新增——点击选中+详情断言、过滤收窄断言（测试侧独立计算）、库目录子行数==`asset_modules_*` 断言、过期丢弃断言（单 evaluate 双点击+MutationObserver，design D4）、`asset-details` 非法路径断言；三门控红态逐一判红。**写死计数更新点名**（改前改后值与依据入修订记录）：`TestImGuiAssetBrowser` 的 summary「共 30 条」与可见 30 与折叠后 6、`TestEditorImGuiShell` 的 `cef_tree_files==30` 与 summary、`TestCefWebPanel` 的 `cef_tree_files==30`（30→30+模块总数，实测两库各 16 则 62）；`TestCodeSourceDisplay` 的 7 条/3 shader-source/1 missing——先核对其 fixture 是否含 shLib，含则按实更新、不含则不动（核对结论入证据）。验收：两后端 exit 0 且每新断言在其门控红态下能红（evidence/3.1-*.txt）。
- [x] 3.2 回归：两后端全量与基线逐条一致；**四个独立用例单独跑**（TestImGuiAssetBrowser/TestCodeSourceDisplay/TestEditorImGuiShell/TestCefWebPanel——不进全量，必须单列）；CoreTests exit 0（evidence/3.2-*.txt）。
- [x] 3.3 截图视觉（主循环，三张 present）：① 选中行高亮 + 详情区路径/大小/时间文本可读；② 过滤框含输入串 + 计数「命中 X / 共 N 条」+ 树只剩命中子树；③ `VulkanShaderLibrary.shLib` 目录展开、模块行可见（evidence/3.3-*.png）。
- [x] 3.4 文档：docs/testing.md（新断言与门控说明）；ROADMAP 阶段 6 立项段措辞对齐（本 change 即 v1→v2 落地批）（evidence/3.4-*.txt）。
- [x] 3.5 最终构建：exit 0 且逐字 BUILD SUCCESSFUL；3.1/3.2 用例复跑一致（evidence/3.5-*.txt）。

## 修订记录

1. 初版（2026-12-04）：依据用户裁定「先完善资产管理器」+ 勾选三项立项。
2. 对抗验证一轮修订（三面 12 条，去重后 8 个独立问题全处置）：
   - 存在-001/影响-002（blocking）：「停平铺」是空操作且不该做（.slang 是内容根真实文件、文件枚举直产）——D3 改**纯加法模型**：平铺源/缺源条目不动，只新增模块虚拟子条目；不产库文件条目（避开同名文件行+目录不合并坑），库目录由树前缀派生。editor-code-source-display 零变化、无需 MODIFIED。
   - 存在-003/影响-001（blocking）：补 MODIFIED——`editor-asset-browser` 协议 Requirement 整条替换（命令集 6→7、错误码 7→8、shader-module 虚拟路径基准段、握手门控字段）。
   - 影响-002（blocking）：asset-details 请求加 `kind` 字段（virtual 与真实路径无法靠形态区分）；虚拟路径基准写进协议路径基准段。
   - 影响-003（blocking）：前端配套点名（PRODUCT_KINDS 放行、KIND_LABELS 标签）；四个不进全量的独立用例在 3.2 单列；五处写死 30 断言在 3.1 逐处点名（含 TestCodeSourceDisplay 先核对 fixture 再定）。
   - 影响-004（blocking）：WS 断开/错误→详情区显式错误文案（不永卡加载中，不新设超时数字）；过滤×折叠裁定=视觉强制展开不改记忆；过滤中刷新重放；「无命中」专用文案。
   - 验收-001（blocking）：1.1 grep 判据写死命令与期望命中数。
   - 验收-002（blocking）：DOM 契约钉死（data-selected/#asset-details/#asset-count）；独立计算方=测试侧对全量路径集按同规则算；模块数读数出口=`asset_modules_*` 读数键。
   - 验收-003（blocking）：红态逐断言构造=握手门控 `assetV2=off-*` 三档 + `E_ASSET_DETAILS`；3.3 三张截图期望画面写死。
   - 验收-004（blocking）：过期丢弃构造=单 evaluate 双点击+MutationObserver 文本序列断言。
   - 另：shader-source-missing「防历史消费方」理由删除（全仓无外部消费方，纯加法模型下该 kind 照旧生产，无需辩护）；proposal「ROADMAP v2 完整形态」措辞与 ROADMAP 对齐（本 change 即 v1→v2 落地批，slang 反射留后续）。

3. 通用接口收口（2026-12-04，用户重申原始要求「每个资产类型都能决定如何展示自己的资源，要做成通用接口」）：初版 asset-details 后端是按 kind 的分派开关，违背通用提供者模型。改：IDisplayProvider 扩 DescribeDetails，后端只路由不分派；设计目标「新增资产类型=写一个提供者+注册一行，前端与后端路由零改」写进 design D1 并配可失败判据（处理函数 grep 不到 kind 开关）。C# 程序集展开等后续类型照此办理（本 change 不含）。
4. 实现裁定（2026-12-05，apply 期间，均未放松既有判据）：
   - 库目录（`<库名>.shLib`）前端**默认折叠**：62 条里 32 个模块行默认不展开（设计只要求「可展开」未定默认态）。理由：240px dock 里 62 行全展开会把现有「点 Shaders 折叠」判据要点的 summary 挤到可视区外；默认折叠后可见基线 30、折叠后 6 与既有断言逐值一致，模块行以「库目录子行数」判据覆盖（DOM 子行存在性不受折叠影响），3.3 截图③由主循环展开库目录。
   - 目录 `open` 读数从「名字=0/1」改为「完整 data-path=0/1」：库目录内的 Shaders 与顶层 Shaders 同名，只按名字取会读到嵌套目录（实测 `E_ASSETBROWSER_COLLAPSE` 假红，open 串里顶层 Shaders 已是 0 但首个同名项是 1）。断言改按完整 path 取顶层值，语义不变。
   - `assetV2` 门控落点 = 资产页 URL 查询串（PROTOCOL.md §5 文档化，生产前端不设即全启用）；测试用 `CASCADED_CEF_ASSET_GATE=off-selection|off-filter|off-modules` 拼进资产页 URL，不新增 WebSocket 字段。
   - 计数基线逐处更新（改前→改后，依据=两库各 16 模块实测）：`TestImGuiAssetBrowser` 真实根 list-assets 30→62、树条目 30→62、summary「共 30 条」→「共 62 条」、初始可见 30→30（模块在默认折叠库目录里）、折叠后可见 6→6；`TestEditorImGuiShell` `cef_tree_files` 30→62、summary「共 30 条」→「共 62 条」；`TestCefWebPanel` `cef_tree_files` 30→62、计数「共 30 条」→「共 62 条」；`TestCodeSourceDisplay` 条目 7→14（fixture 含 shLib：Vulkan 3 + D3D12 4 = 7 条模块），其中 3 shader-source / 1 missing / 2 csharp-source / 1 omitted 不变，新增 7 shader-module。
