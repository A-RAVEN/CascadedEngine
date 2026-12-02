# Design: cef-realtime-web-panel

> 依据：`openspec/changes/cef-accelerated-osr-spike/`（结论 7.1 + 八项实测 + 修订记录 1–21）与对抗验证五面 20 条 claim 的处置（见 tasks.md 修订记录）。spike 验证过的参数组合直接继承，不重新发明。

## D1 模块形态：`CefWebView/`（C++，引擎模块）

- 新模块 `CefWebView/`（进 `docs/architecture.md` 子项目索引），从 spike 探针提炼：`CefHost`（cef_host.h:22）、`FrameConsumer`（frame_consumer.h:16）、`D3D12Copier`（d3d12_copy.h:13）、**`VulkanCopier`**（vulkan_copy.h:25——存在面纠正：初版误写 VulkanImporter）。探针保留在 `Test/CefOsrSpike/` 作回归工具。
- **宿主 exe 点名（影响面 003）**：本仓库唯一候选宿主是 `GPUBackendTester.exe`（编辑器载体）。`CefExecuteProcess` 分派 MUST 在 `main` 入口最前、**早于** `MiniDump::EnableAutoDump` 与 `_CrtSetReportHook2`——否则每个 CEF 子进程继承崩溃处理器、把 `crash_*.dmp` 写进工作目录（`check_csharp_host_failures.py` 的 new_dumps==0 判据会被打破）。入口是 `main` 不是 `wmain`（影响面纠正）。
- **libcef delay-load**：exe 静态导入表不含 libcef（delay-load + 完整 `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)` + `AddDllDirectory(bin/cef)` 序列，spike 探针同款）；`bin/cef` 未落位时仅 CEF 面板功能不可用（显式报错），36 条单跑 + 22 条全量入口不受影响。
- **Optimus/PowerXpress 符号（影响面 003③）**：驱动只读主模块导出表，无法移到别的 DLL——接受「导出即给全部 22 条用例钉高性能 GPU」这一进程级效果，并在测试中加 adapter 读数（导出前后 run-all 的适配器一致；本机独显 RTX 4070 本就是既有测试的运行卡）。.def 纯 ASCII（spike 实测 UTF-8 注释吃掉 EXPORTS 段）。
- **消息泵**：`CefDoMessageLoopWork` 并入引擎主循环每帧；`windowless_frame_rate=60`（出处：spike design D5 + 修订记录 1——初版误引修订 15，三面同指；显示器实测刷新率见 spike 5.1）。
- **生命周期**：挂引擎 Shutdown；测量沿用 spike 修订 19/20（预热轮 + CefShutdown 后取点）。

## D2 帧通路（pooled 优先，参数照抄 spike）

- **契约**：回调内完成「打开→拷贝→等完成」；每帧重开句柄、绝不按句柄缓存；无 keyed mutex。
- **D3D12**：`OpenSharedHandle` 直开；源 simultaneous-access 记录 + 全程 COMMON（spike 修订 18）；目标纹理 pooled 复用（无 simultaneous-access）；fence CPU 等。
- **Vulkan（影响面 001 修订）**：设备创建**先探测** `VK_KHR_external_memory_win32`（`DeviceHasExtension`，GPL 扩展示例先例）再请求——不探测则缺扩展机器上 `vkCreateDevice` 返回 `VK_ERROR_EXTENSION_NOT_PRESENT`、整个后端初始化失败（全部 Vulkan 用例起不来）。缺扩展 → 不请求、CEF 面板显式错误态、其它功能不受影响。导入参数照 spike 4.1；pooled 策略（spike 修订 17 定义）。
- **上屏**：pooled 目标纹理注册为后端 GPUTexture，经 `IImGui.SceneView(title,id,tex)`（IImGui.h:72-73）外部纹理路径进面板。

## D3 C# 绑定（CodeGen 正路——影响面未立案①修订）

- **门面形状 = 生成器的输入形状**：写成带 `CA_BIND` / `CA_BIND_REVERSE` 的 **C++ 接口类**（`ICefPanel`：create/destroy/pump/get_latest_texture + 反向 `ICefPanelCallback`：OnFrameReady/OnLoadEnd/OnConsoleMessage）——「函数表 + 不透明 user」是生成器的**产物**，纯 C 头不是可投影输入（初版写错）。`build.py` 的 `CODEGEN_ANNOTATED` 是反射/序列化/哈希类型清单，与本绑定无关，不加。
- **连带校验（tasks 3.1 逐条点名）**：`interface-ids.lock`（host 段 high water 15 → 新接口取 16，段内连续）、`check_bindable_audit.py`（INTERFACES 表 + 唯一审计表加行）、`check_binding_baseline.py`（新产物登记 + 换锚：封存旧锚 203 条 + 新锚 + 差异入档）、`BindingRegistry`（1..N 连续；若动 `EngineApi` 布局则 `kEngineApiVersion` 同步）、`CSharpHost/README.md` 接口编号表 + `check_csharp_host_readme.py`。
- C# 侧 `CefPanelHost`：实现 `IImGuiUI` 面板契约，持有浏览器句柄，纹理交 SceneView；输入方法 `SendMouseMove/Click/Wheel`（CEF 原生 `SendMouseClickEvent`/`SendMouseWheelEvent`，cef_browser.h:760/784）。

## D4 面板切换：纹理源 CEF、输入 CEF 原生、oracle 复用 CDP（一致面 002 修订）

- **纹理源**：`ImGuiEditorShell` 资产面板从 `WebViewPanelHost`（快照）换成 `CefPanelHost`。
- **输入**：CDP `Input.dispatchMouseEvent` → CEF 原生 `SendMouse*`（坐标沿用主视口相对换算，editor-imgui-shell 修订 15 的坐标系，含浮窗态）。
- **oracle（details.open 等 DOM 读取）**：CEF 门面**不做**脚本求值（初版「oracle 复用」无实现路径——探针全树无 ExecuteJavaScript）；改为 **CEF 开 `--remote-debugging-port`，oracle 复用现有 AssetBrowserProbe 的 CDP 读取链**（读 `details.open`/条目数/rects 的那部分原样工作，只是 CDP 端点从 WebView2 换成 CEF）。键盘/IME 不在本期（proposal 同步删 SendKeyEvent——存在面观察）。
- **`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 处置（三面同指）**：该键全仓只有 `ImGuiEditorShell` 读（EditorWindow/SpikeWindow 用写死常量 30）——随快照链退役**删除**（代码 + `CSharpHost/README.md` 配置表 + 第 191 行整段同批改），不存在「仅独立壳窗」形态（初版写错）。
- **`WebViewPanelHost` 类保留的真实理由（影响面未立案③纠正）**：剩余消费者是 `AssetBrowserProbe`（`TestImGuiAssetBrowser`）与 `WebViewPanelProbe`（`TestImGuiWebViewPanel`）两个独立用例——**不是**独立壳窗（`EditorWindow` 用自己的 `m_DockController`，不用它）。删除其 CapturePreview 链路会打红那两个用例，故类与其快照能力完整保留，仅 `ImGuiEditorShell` 不再调用。

## D5 打包与隔离（影响面 002 修订）

- CEF 运行时落 `bin/cef/`：**落位脚本排除 `vulkan-1.dll` 与 `d3dcompiler_47.dll`**（CEF 包内含这两个——实测 Release 目录 985,600 与 4,753,864 字节；不排除则 `AddDllDirectory(bin/cef)` 把它们加进全进程搜索顺序，产品 Vulkan 后端的裸名 `LoadLibraryA("vulkan-1.dll")` 可能装到 CEF 那份，「隔离」承诺与机制相反）。
- 加载序列完整写死：`SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)` → `AddDllDirectory(bin/cef)` → delay-load libcef（spike 探针已验证的可用序列；少第一步 libcef 加载不到）。
- 验收三件套：`bin/cef/` 内**无** `vulkan-1.dll`/`d3dcompiler_47.dll`（逐条 Test-Path 否定）；产品后端加载的 `vulkan-1.dll` 路径读数（≠ bin/cef 下）；run-all 两后端全绿。
- 体积（三面同指，改实测口径）：Release-only ≈ **422MB**（Release 334.9MB + Resources 87.4MB）；含 Debug ≈ **846MB**（Debug libcef.dll 424.0MB）。初版「+500/+350MB」作废。发布只带 Release。
- 下载：复用 spike `fetch-cef.ps1`（158.0.6 标准包 370,677,054 字节 + sha1 `d26c98395260cec5748237018f141dbf79502b5c`）；落位接进构建（POST_BUILD），未落位时 CEF 面板显式不可用、不影响其它用例。

## D6 测试与判据锚（验收面两轮修订）

- **观测对象分工**：实时性用 spike 的 D1a 动态测试页（有帧计数器条纹）验证「条纹连续 N 帧前进」（N=120，spike 样本数先例）；内容与输入用真实 `assets.html` 验证。**CEF 视图尺寸跟随面板内容区**（用户 2026-12-02 明令：「CEF视图固定尺寸这个规格从一开始就不该存在」；内容区变化时 WasResized，显示不拉伸变形；测试判据读实际视图尺寸，不写死 1280×720——原「固定 1280×720」条款作废，那是把 spike 测试页画布尺寸误抬成产品规格，修订记录 19）。
- **内容判据（验收面 A 修订：像素采样在真实页上是空洞的，改 oracle 为主）**：assets.html 的内容判据 = **CDP oracle 读数**（条目数=30、顶层目录 Game/Images/Models/Shaders、`details.open` 状态、visible 计数——editor-imgui-shell 已验证的那组断言，具体、可失败）；像素比对只用于 D1a 测试页（写死色块）。assets 静态副本复用 spike 已存在的 `Test/CefOsrSpike/resources/assets-static.html`（不新生成）。
- **CDP 客户端（验收面 B 修订）**：「复用现有 CDP 读取链」不成立——现有 oracle 是 WebView2 的 `ExecuteScriptAsync`（WebViewPanelHost.cs:627），全仓没有 CDP 客户端。新增实现项：**C# 迷你 CDP 客户端**（`HttpClient` 取 `/json/list` + `ClientWebSocket` 发 `Runtime.evaluate`，只实现 oracle 需要的求值；放 `CefPanelHost` 侧，C# 写 WebSocket 是小事），连接 CEF 的 `--remote-debugging-port`。oracle 断言本身（条目数/目录/details.open）沿用既有逻辑。
- **输入判据（溯源面 001 + 验收面 D 修订）**：删「输入到画面 ≤16.667ms」（无出处）。改为「输入帧号差 ≤2 个回调帧」，定义写死：**注入打戳** = 调 `SendMouse*` 时记录当前 CEF 回调序号；**反映检测** = 后续回调帧里 CDP oracle 读到 `details.open` 变化（点击）或条纹/rAF 计数变化（滚轮）；**差值** = 反映帧回调序号 − 注入帧回调序号。判据 ≤2 为首版容差（推导：下一 vsync 生效 + 一帧余量），apply 实测分布后如需调整按 §7 修订。测试注入方式分两层写清：headless 用例（TestCefWebPanel）直接调 CEF 原生 `SendMouse*`（被测链本身）；交互验收（3.2/5.2）用 SendInput 真实鼠标走全链。
- **TestEditorImGuiShell 处置（影响面 004 修订）**：不是「零回归」是「语义保持、机制换血」——六组绑快照链的断言逐组换成 CEF 链等价物（捕获计数→CEF 帧计数、帧差→回调间隔、配置键断言随键退役删除、closed→CefPanelHost 关闭读数）；换锚登记进本 change evidence。
- **红态门控（验收面 004 补任务）**：`no-cef-init`（断 CEF 初始化 → 面板显式错误态非黑图）、`no-vulkan-ext`（模拟缺扩展 → 显式错误态且其它功能正常）、`snapshot-fallback`（强制退回快照纹理 → 用例必须检出判红），实现进 tasks 1.1/2.2/3.2。
- **5.2 视觉验收可操作化（验收面 C 修订）**：① 实时性证据 = 间隔 ≥30 个回调帧的两张截图，帧计数器读数不同（同一张静态图判红）；② 浮窗构造 = SendInput 拖拽（editor-imgui-shell 4.1 同款脚本）；③ 红态 = `no-cef-init` 下面板显式错误态截图；三张图都 present 给用户。
- **回归**：run-all 两后端、CoreTests、`TestImGuiAssetBrowser`（快照探针链，不动）、`TestEditorWindowPanel`（独立壳窗，不动）。
- **生命周期**：spike 修订 19/20（预热轮 + CefShutdown 后取点）。

## D7 风险与缓解

| 风险 | 缓解 |
|---|---|
| Vulkan 扩展缺失机器 | D2 探测 + 显式降级（不影响其它功能） |
| CEF 体积（Release-only ≈422MB） | 发布只带 Release；sha1 钉死；文档写明 |
| 升级节奏（扩展通道约 8 周，CEF 分支文档） | 版本写死 158.0.6；tasks 5.1 升级流程文档 |
| Optimus 符号改变 22 条用例 GPU 偏好 | D1：adapter 读数进测试，导出前后一致 |
| CEF 子进程崩溃写 dump | D1：dispatch 在 MiniDump 钩子之前 |
| 回调在主线程吃帧 | p95≤16.667ms 判据 + pooled（0.781ms 实测） |
