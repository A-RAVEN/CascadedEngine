# Tasks: cef-realtime-web-panel

> 验收口径：每条给「命令 / 产物 + 期望读数」，期望写死；红态存 evidence/。参数组合一律继承 cef-accelerated-osr-spike 的实测结论。实现类子 agent，构建/测试/视觉主循环；编辑器相关验收必须截图 present 给用户（AGENTS §2）。证据命名：evidence/<任务号>-*。

## 1. CefWebView 模块（C++）
- [x] 1.1 建 `CefWebView/` 模块（根 CMakeLists 登记 + `docs/architecture.md` 索引）：从 spike 探针提炼 CefHost/FrameConsumer/D3D12Copier/VulkanCopier；**宿主 exe = GPUBackendTester.exe，`CefExecuteProcess` 分派在 `main` 最前、早于 MiniDump/`_CrtSetReportHook2`**；`CefDoMessageLoopWork` 并入主循环；`windowless_frame_rate=60`；适配器钉死 + 纯 ASCII .def 导出两符号；门控 `no-cef-init`（断初始化 → 面板显式错误态）。验收：CEF 初始化成功（版本 158.0.6/帧率锚/两侧适配器 id 相等）；cef.log 无 `scoped_com_initializer` FATAL、无 pak/icu 错误；CEF 子进程不产生 `crash_*.dmp`（`check_csharp_host_failures.py` 过）；`no-cef-init` 门控下面板显式错误态非黑图（evidence/1.1-*.txt）。
- [x] 1.2 CEF 下载/落位产品化（spike fetch-cef.ps1：158.0.6 标准包 370,677,054 字节 + sha1 `d26c98395260cec5748237018f141dbf79502b5c`）：落 `bin/cef/` **且排除 `vulkan-1.dll`/`d3dcompiler_47.dll`**（libcef.dll Release/Resources/locales/icudtl.dat/*.pak/LICENSE.txt 六项 Test-Path 全过 + 该两 DLL 在 bin/cef 内 Test-Path 全**否**）；加载序列 `SetDefaultDllDirectories` + `AddDllDirectory(bin/cef)` + delay-load；落位接进构建 POST_BUILD。验收：产品后端加载的 vulkan-1.dll 路径读数 ≠ bin/cef；run-all 两后端全绿；bin/cef 未落位时其它用例不受影响（evidence/1.2-*.txt）。

## 2. 帧通路接渲染后端
- [x] 2.1 D3D12 通路：`OpenSharedHandle` 直开 + 源 simultaneous-access 记录全程 COMMON + pooled 目标纹理 + fence CPU 等，注册为后端 GPUTexture。验收：面板连续 ≥120 帧、采样点一致率 100%、回调内 p95 ≤16.667ms（evidence/2.1-*.txt）。
- [x] 2.2 Vulkan 通路：设备创建**先 `DeviceHasExtension` 探测** `VK_KHR_external_memory_win32` 再请求（GPL 先例；缺扩展 → 不请求 + CEF 面板显式错误态 + 其它功能不受影响）+ `D3D11_TEXTURE` 导入（GENERAL+EXTERNAL 队列族+dedicated）+ pooled 复用；门控 `no-vulkan-ext`。验收：同 2.1 读数 + `memory_type_bits` 交集非 0 + `no-vulkan-ext` 门控下面板显式错误态且 run-all 其余用例全绿（evidence/2.2-*.txt）。

## 3. C# 绑定与面板切换
- [x] 3.1 CodeGen 接入：门面写成 `CA_BIND`/`CA_BIND_REVERSE` 的 **C++ 接口类**（`ICefPanel` + 反向 `ICefPanelCallback`：OnFrameReady/OnLoadEnd/OnConsoleMessage）——不写纯 C 头（生成器输入是接口类不是函数表）。验收（逐条点名）：`interface-ids.lock` host 段取 16 且连续；`check_bindable_audit.py` 过（INTERFACES+审计表加行）；`check_binding_baseline.py --baseline <新锚>` 过（旧锚 203 条封存 + 新锚 + 差异入档）；`BindingRegistry` 1..N 连续；`check_csharp_host_readme.py` 过；C# `CefPanelHost` 创建/销毁面板并收到 OnFrameReady（evidence/3.1-*.txt）。
- [x] 3.2 资产浏览器面板切换：纹理源换 `CefPanelHost`（视图尺寸条款已废，由 3.3 改为跟随面板内容区——修订记录 19）；输入 CDP→CEF 原生 `SendMouse*`（主视口相对坐标，含浮窗态）；**新写 C# 迷你 CDP 客户端**（`HttpClient` 取 `/json/list` + `ClientWebSocket` 发 `Runtime.evaluate`，放 CefPanelHost 侧，连 CEF `--remote-debugging-port`）承载 oracle（现有 oracle 是 WebView2 `ExecuteScriptAsync`，全仓无 CDP 客户端，不是零改复用）；`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 删除（ImGuiEditorShell 读取点 + `CSharpHost/README.md` 配置表与第 191 行整段同批改）；`WebViewPanelHost` 类与快照能力保留（消费者=TestImGuiAssetBrowser/TestImGuiWebViewPanel）；门控 `snapshot-fallback`（强制退回快照纹理）。验收：D1a 测试页条纹连续 120 帧前进；真实鼠标（SendInput 全链）点 Shaders → details.open 1→0（新 CDP 客户端读回）；滚轮滚树；输入帧号差 ≤2 个回调帧（注入打戳=SendMouse* 时记回调序号，反映=oracle 读到变化，定义见 design D6）；浮窗态坐标正确；`snapshot-fallback` 门控下用例判红（evidence/3.2-*.txt + 截图）。
- [x] 3.3 CEF 视图跟随面板尺寸（用户 2026-12-02 明令：「CEF视图固定尺寸这个规格从一开始就不该存在」，起因「资产浏览器的GUI被压扁了」；原「固定 1280×720」条款作废，见修订记录 19）：`CefPanelHost` 在面板内容区尺寸变化时 WasResized 到内容区尺寸（物理像素），纹理随之为内容区宽高比；`ImGuiEditorShell` 显示端按内容区 1:1 显示，不再把固定 1280×720 纹理拉伸进内容区；输入映射（PumpInput 的 viewX/viewY）与 oracle 页内坐标换算改用当前视图尺寸；`TestCefWebPanel`/`TestEditorImGuiShell` 的 D1a 判据改为读实际视图尺寸（D1a 页 canvas 自身固定 1280×720，视图小于它时条纹区必须仍在可视范围内，必要时用例调窗口/面板尺寸保证）。验收：① headless 两后端 `TestCefWebPanel`/`TestEditorImGuiShell` exit 0（全部判据按实际视图尺寸）；② 无变形判据（能失败）：CDP oracle 读 `window.innerWidth/innerHeight` 与 `cef_view_rect` 宽高逐值相等（容差 ≤1 物理像素）；③ 交互截图两张（默认窗口一张、拉高资产面板后一张），页面无纵向压扁、文字可读，present 给用户（evidence/3.3-*.txt/png）。

## 4. 用例与回归
- [x] 4.1 `TestCefWebPanel` 注册四处（--list/--test/docs/testing.md/回归清单）：实时性（D1a 页条纹 120 帧前进，采样按实际视图尺寸——修订记录 19）+ 内容（assets.html 用 CDP oracle 读数：条目数=30、顶层目录、details.open——像素比对只用于 D1a 页）+ 输入（headless 直调 CEF 原生 SendMouse*：点树/滚轮 + 帧号差 ≤2）+ 性能（回调内 p95 ≤16.667ms）+ 两后端 + 红态（no-cef-init/no-vulkan-ext/snapshot-fallback 三门控逐一判红）。验收：四处都在；两后端 exit 0；三门控各自变红（evidence/4.1-*.txt）。
- [x] 4.2 `TestEditorImGuiShell` 资产面板断言换血（语义保持、机制换 CEF 链）：六组快照链断言（asset_capture_ok 40 秒/10 帧不增/帧差 ≥30/配置 8/300/asset_closed=1/捕获读数键）逐组换成 CEF 等价物（CEF 帧计数/回调间隔/配置键断言随键退役删除/closed→CefPanelHost 关闭读数），换锚登记 evidence；`TestImGuiAssetBrowser` 与 `TestEditorWindowPanel` 不动。验收：TestEditorImGuiShell 两后端 exit 0 且新断言在红态门控下能红（evidence/4.2-*.txt）。
- [x] 4.3 回归：run-all 两后端 + CoreTests 零差异；导出 Optimus 符号前后 run-all 的 adapter 读数一致（evidence/4.3-*.txt）。
- [x] 4.4 生命周期：编辑器内 CEF 面板（spike 修订 19/20：预热轮 + CefShutdown 后取点）无泄漏无残留（evidence/4.4-*.txt）。

## 5. 文档与收尾（主循环）
- [x] 5.1 文档同步：`CSharpHost/README.md`（配置表删 CAPTURE_INTERVAL + 第 191 行整段重写 + 接口编号表）、`docs/architecture.md`（CefWebView）、`docs/testing.md`（新用例）、CEF 升级流程文档（钉 158.0.6、扩展通道约 8 周评估、升级步骤）、LICENSE 随包说明、体积实测口径（Release-only ≈422MB/含 Debug ≈846MB）（evidence/5.1-*.txt）。
- [x] 5.2 截图视觉（主循环，PrintWindow 不置前）：三张——① 间隔 ≥30 回调帧的两张面板截图且帧计数器读数不同（同一静态图判红）；② SendInput 拖拽出的浮窗（editor-imgui-shell 4.1 同款脚本）；③ `no-cef-init` 门控下面板显式错误态。三张 present 给用户（evidence/5.2-*.png + 核对记录）。
- [x] 5.3 编译验证（最后）：BUILD SUCCESSFUL + 复跑一致（evidence/5.3-构建.txt）。

## 修订记录（对抗审查首轮，五面 20 claim（14 blocking）+ 影响面 4 未立案 + 存在面 2 观察，主循环复核全部采纳或部分采纳，0 驳回）
1. **补 MODIFIED 与事实纠正**（一致-001，blocking）：editor-imgui-shell **未归档**（8/8 勾但仍在 changes/，初版 proposal 误称已归档）；已生效 `openspec/specs/imgui-asset-browser/spec.md:52/54` 明写「点击 MUST 走探针 CDP 转发」——换 CEF 原生输入必须出 MODIFIED（见 specs/imgui-asset-browser/spec.md 增量）；editor-imgui-shell 的 spec 增量在其归档时同步（其用例断言换血见 tasks 4.2）。
2. **oracle 改 CDP 复用**（一致-002，blocking）：CEF 门面无脚本求值（探针全树 ExecuteJavaScript 零命中），details.open 读不了。改：CEF 开 `--remote-debugging-port`，oracle 复用 AssetBrowserProbe 的 CDP 读取链（端点换 CEF）；门面不做脚本求值。改前：「AssetBrowserProbe 的 oracle 复用」无实现路径；改后：D4 明确分工（纹理 CEF/输入 CEF 原生/oracle CDP）。
3. **输入延迟判据**（溯源-001、验收-002，blocking）：「≤16.667ms」无出处（spike 未测输入、实测回调间隔 p95 已 21–31ms）。改：「输入帧号→画面反映帧号差 ≤2 个回调帧」（推导+可调容差写明）。
4. **Vulkan 扩展先探测**（影响-001，blocking）：无条件请求 → 缺扩展机器 `vkCreateDevice` 硬失败、全部 Vulkan 用例起不来。改：`DeviceHasExtension` 探测（GPL 先例）+ 缺扩展显式降级；spec 加探测 MUST。
5. **AddDllDirectory 与隔离互斥**（影响-002，blocking）：CEF 包含 vulkan-1.dll/d3dcompiler_47.dll（实测 985,600/4,753,864 字节），整目录复制 + AddDllDirectory = 把它们加进全进程搜索路径。改：落位排除两 DLL + 完整加载序列（SetDefaultDllDirectories 第一步）+ 验收三件套（含后端加载路径读数）。
6. **宿主 exe 点名与入口顺序**（影响-003，blocking）：宿主=GPUBackendTester.exe（初版没点名）；dispatch 必须在 MiniDump/CRT 钩子前（否则 CEF 子进程写 crash_*.dmp 打破 check_csharp_host_failures.py）；入口是 main 非 wmain；Optimus 符号的进程级 GPU 偏好用 adapter 读数对冲。
7. **TestEditorImGuiShell 换血**（影响-004、验收-003，blocking）：六组断言绑死快照链，「零回归」与「换 oracle」互斥。改：tasks 4.2 逐组换 CEF 等价物 + 换锚登记；spec 措辞改「语义保持、机制换血」。
8. **CAPTURE_INTERVAL 删除**（一致-003、存在-003、溯源-003，blocking）：该键只有 ImGuiEditorShell 读（独立壳窗写死 30），「仅独立壳窗」是假行为。改：随快照链退役删除（代码+配置表+README 第 191 行整段）。
9. **实时性/内容观测分工**（验收-001，blocking）：真实 assets.html 无帧计数器条纹。改：实时性用 D1a 动态测试页（条纹前进）、内容/输入用 assets.html（静态副本写死采样点）。
10. **红态门控补任务**（验收-004，blocking）：`no-cef-init`/`no-vulkan-ext` 实现进 tasks 1.1/2.2；5.2 视觉验收补可操作判据。
11. **CodeGen 门面形状**（影响面未立案①）：纯 C 门面是产物不是输入。改：门面写 CA_BIND/CA_BIND_REVERSE 接口类；tasks 3.1 拆出四个真实校验（interface-ids.lock=16/audit/baseline 换锚/README 表），弃用不可能失败的 check_bindings.py 判据。
12. **WebViewPanelHost 保留理由**（影响面未立案③、一致-003）：独立壳窗不用它；真实消费者是两个独立用例。改：D4 写明，快照能力完整保留。
13. **体积实测口径**（溯源-002、存在-004、影响面未立案④）：Release-only ≈422MB（334.9+87.4）、含 Debug ≈846MB；初版 +500/+350MB 作废。
14. **杂项**：VulkanImporter→VulkanCopier（存在-001）；windowless_frame_rate 出处改 spike design D5+修订 1（存在-002/一致-004/溯源-004）；删 SendKeyEvent（与不做键盘矛盾，存在面观察）；「vsync 预算锚」改「帧率锚」；「3–5 进程」改实测落盘不预设；spike tasks.md/design.md 双重编码归档时修复（一致面附带）。
15. **内容判据去空洞化**（验收面复核 A，blocking）：「静态副本写死采样点」无点位/无生成任务、背景点空白页可过、坐标与面板尺寸不匹配。改：assets.html 内容判据 = CDP oracle 读数（条目数/顶层目录/details.open，沿用 editor-imgui-shell 已验证断言组）；像素比对只用于 D1a 页；CEF 视图固定 1280×720 与面板尺寸解耦；静态副本复用 spike 已有的 `Test/CefOsrSpike/resources/assets-static.html`。
16. **CDP 客户端是新写不是复用**（验收面复核 B，blocking）：现有 oracle 是 WebView2 `ExecuteScriptAsync`（WebViewPanelHost.cs:627），全仓无 CDP 客户端。改：tasks 3.2 新增 C# 迷你 CDP 客户端实现项（HttpClient + ClientWebSocket + Runtime.evaluate，CefPanelHost 侧）；spec 同步注明。
17. **5.2 可操作化 + 快照红态门控**（验收面复核 C，blocking）：改前三张图无期望内容/浮窗无构造/红态无门控。改：三张图判据写死（计数器不同的双图/拖拽浮窗/no-cef-init 错误态）+ 新增 `snapshot-fallback` 门控进 tasks 3.2/4.1。
18. **输入帧号检测定义**（验收面复核 D，blocking）：改前「画面反映帧号」无检测方。改：注入打戳（SendMouse* 时记 CEF 回调序号）+ 反映检测（CDP oracle 读 details.open 变化或条纹/rAF 计数变化）+ 差值定义写进 design D6；测试注入分两层（headless 直调 SendMouse*、交互验收 SendInput 全链）；≤2 容差标注「首版，apply 实测后按 §7 可调」。
19. **废除「CEF 视图固定 1280×720」**（用户 2026-12-02 明令，原话：「CEF视图固定尺寸这个规格从一开始就不该存在」「这是常识，你写死分辨率说明你缺乏常识」；起因：用户实测「资产浏览器的GUI被压扁了」——1280×720 纹理被拉伸进 270×228 内容区）。根因：修订记录 15 把 spike 测试页画布尺寸误抬成产品规格（为采样坐标解耦的测试便利）。改前：design D6「CEF 视图尺寸固定 1280×720（面板缩放显示纹理，采样坐标与面板尺寸解耦）」、spec 场景「CEF 视图固定 1280×720，坐标与面板尺寸解耦」、tasks 3.2/4.1 同口径。改后：视图尺寸跟随面板内容区（WasResized）、显示不拉伸变形、输入与 oracle 换算按当前视图尺寸、测试读实际视图尺寸；新增任务 3.3（含能失败的无变形判据：oracle innerWidth/innerHeight == cef_view_rect 宽高 ±1px）。不放松核对：原 3.2/4.1 的实时性/输入/门控判据全部保留，仅尺寸来源从写死改为实测；D1a 120 帧、帧号差 ≤2、三门控判红不变。
