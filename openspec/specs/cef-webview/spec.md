# cef-webview Specification

## Purpose

CEF（Chromium Embedded Framework 158.0.6）加速离屏帧接入产品面板（本能力由 `cef-realtime-web-panel` 落地并归档）：新增 `CefWebView` 模块把 CEF 进程分派、`CefDoMessageLoopWork` 与引擎生命周期绑定，加速帧共享句柄经 D3D12 直开或 Vulkan pooled 导入进后端纹理；资产浏览器面板纹理源从 WebView2 `CapturePreview` 快照换成 CEF 实时帧，鼠标输入走 CEF 原生 `SendMouse*`，DOM oracle 走 CDP；CEF 运行时隔离落位 `bin/cef/` 并以 delay-load/`AddDllDirectory` 防 DLL 劫持。键盘/IME、多面板并发、CEF 自动升级不在本能力内。

> 通用约定：① 帧通路参数组合继承 `cef-accelerated-osr-spike` 的实测结论（其 evidence/7.1-结论.md 与修订记录 1–21）；② 性能锚 = `windowless_frame_rate`（60）的帧间隔预算 16.667ms；③ 「回调内契约」= 打开→拷贝→等完成全部在 `OnAcceleratedPaint` 返回前完成、句柄不跨帧缓存；④ 观测分工：实时性用 spike D1a 动态测试页（帧计数器条纹），内容与输入用真实 assets.html（静态副本写死采样点 + CDP oracle）。
## Requirements
### Requirement: CEF 宿主必须作为引擎模块运行并并入主循环

MUST 有 `CefWebView/` 模块：宿主 exe = `GPUBackendTester.exe`，`CefExecuteProcess` 分派 MUST 在 `main` 最前、早于 MiniDump 与 CRT 钩子（子进程 MUST NOT 碰 COM、MUST NOT 继承崩溃处理器）；`CefDoMessageLoopWork` MUST 并入引擎主循环每帧调用；`windowless_frame_rate` MUST 显式设置（默认 60）；适配器 MUST 钉死（导出 `NvOptimusEnablement`/`AmdPowerXpressRequestHighPerformance` 纯 ASCII .def + `--gpu-vendor-id`/`--gpu-device-id` 与引擎设备一致，错配 MUST 显式报错；导出符号的进程级 GPU 偏好 MUST 以 run-all 前后 adapter 读数一致对冲）；CEF 初始化/关闭 MUST 挂引擎生命周期；libcef MUST delay-load（未落位时仅 CEF 面板不可用、显式报错，其它用例不受影响）。

#### Scenario: 宿主启动且适配器一致

- **WHEN** 编辑器以 CEF 面板启动
- **THEN** 读数 MUST 含 CEF 版本（158.0.6）、`windowless_frame_rate` 值、两侧 vendor/device id 相等；CEF 初始化失败 MUST 显式报错点名原因，MUST NOT 黑图静默

#### Scenario: 子进程不撞 COM、不写 dump

- **WHEN** CEF 拉起 GPU/渲染/工具子进程（含杀 renderer/页面崩溃操作）
- **THEN** cef.log MUST NOT 出现 `scoped_com_initializer` FATAL / `RPC_E_CHANGED_MODE`；工作目录 MUST NOT 新增 `crash_*.dmp`（`check_csharp_host_failures.py` 过）

### Requirement: 帧通路必须探测扩展、pooled 复用且遵守回调内契约

D3D12 MUST 用 `OpenSharedHandle` 直开（源 simultaneous-access 记录 + 全程 COMMON，目标无 simultaneous-access）；Vulkan MUST **先 `DeviceHasExtension` 探测** `VK_KHR_external_memory_win32` 再请求（缺扩展 → 不请求、CEF 面板显式错误态、其它功能不受影响），导入按 `D3D11_TEXTURE`（GENERAL 布局 + `VK_QUEUE_FAMILY_EXTERNAL` 所有权转移 + dedicated 分配）；两条路 MUST 用 pooled 目标纹理（复用自有目标镜像/内存，源镜像每帧重建导入）；MUST NOT 按句柄缓存。

#### Scenario: 每帧拷贝进 pooled 纹理

- **WHEN** 面板连续显示 ≥120 帧
- **THEN** 每帧采样点与页面当前帧一致（一致率 100%，分母=实际回调数 ≥120）；任一帧失败 MUST 报原始错误码 + 帧号；`memory_type_bits` 交集非 0（Vulkan）

#### Scenario: 缺扩展显式降级（门控 no-vulkan-ext）

- **WHEN** 门控模拟 Vulkan 设备无 `VK_KHR_external_memory_win32`
- **THEN** 设备创建 MUST NOT 请求该扩展（不触发 `VK_ERROR_EXTENSION_NOT_PRESENT`）；CEF 面板 MUST 显示显式错误态（点名缺扩展），其它面板与全部既有用例 MUST 不受影响

### Requirement: 资产浏览器面板必须用 CEF 实时帧、CEF 原生输入与 CDP oracle

`ImGuiEditorShell` 资产浏览器面板纹理源 MUST 为 `CefPanelHost`（CEF 实时帧），MUST NOT 再经 CapturePreview 快照；鼠标输入 MUST 经 CEF 原生 `SendMouse*`（主视口相对坐标系，含浮窗态换算）；oracle MUST 经 CDP 读取（CEF 开 `--remote-debugging-port`；**实现 = 新写 C# 迷你 CDP 客户端**：`HttpClient` 取 `/json/list` + `ClientWebSocket` 发 `Runtime.evaluate`——现有 oracle 是 WebView2 `ExecuteScriptAsync`，全仓无 CDP 客户端，不存在「零改复用」）；`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` MUST 随快照链退役删除（代码 + 配置表 + `CSharpHost/README.md` 第 191 行整段）；`WebViewPanelHost` 类与快照能力 MUST 保留（消费者为 `TestImGuiAssetBrowser`/`TestImGuiWebViewPanel`）。**CEF 视图尺寸 MUST 跟随面板内容区尺寸**（内容区变化时 WasResized，物理像素），显示 MUST NOT 拉伸变形（纹理宽高比 = 内容区宽高比；用户 2026-12-02 明令：「CEF视图固定尺寸这个规格从一开始就不该存在」）；输入映射与 oracle 页内坐标 MUST 按当前视图尺寸换算，MUST NOT 写死 1280×720。面板 MUST 按真实键盘焦点接收编辑键、提交文本与 Windows IME 组合更新、提交和取消；浮窗候选位置 MUST 跟随实际输入框。失焦或页签隐藏 MUST 结束活跃组合并释放文本焦点。

#### Scenario: 面板实时且可交互

- **WHEN** D1a 动态测试页（CEF 视图跟随面板内容区，采样按实际视图尺寸换算）嵌入面板连续显示，且真实鼠标（SendInput 链）在 assets.html 面板滚轮 + 点击树节点
- **THEN** 帧计数器条纹连续 120 帧前进；树滚动可见、`details.open` 1→0（CDP oracle 读回）；**输入帧号差**（注入时记录 CEF 回调序号，反映=后续帧 CDP oracle 读到 `details.open` 变化或条纹/rAF 计数变化）≤2 个回调帧（首版容差，apply 实测分布后按 §7 可调）；**红态：退回快照纹理（门控 `snapshot-fallback`）或 CDP 合成输入判红**

#### Scenario: 浮窗态输入坐标正确

- **WHEN** 资产浏览器拖出为平台视口后滚轮/点击
- **THEN** 命中判定与页面坐标 MUST 用事件窗口局部坐标换算到主视口相对（editor-imgui-shell 修订记录 15 的同一坐标系），转发计数增长

#### Scenario: 在资产搜索框输入中文
- **WHEN** 用户点击资产搜索框，通过系统拼音输入法组合并选词，随后用退格修改查询
- **THEN** 预编辑期间可见组合反馈，系统候选随当前输入框定位；选词只提交一次，最终搜索框文本及过滤结果与输入相符，编辑器相机和玩法动作没有副作用

#### Scenario: 组合取消与切换目标
- **WHEN** 在资产搜索框组合期间按 Escape 取消，再次组合时切换到 Console 页签，随后聚焦 Inspector 并输入
- **THEN** 取消和隐藏均不会留下半段提交、重复字符或活动候选；隐藏面板不再接收文本，新焦点可正常编辑；同样的焦点与候选定位规则适用于浮动资产窗

### Requirement: CEF 运行时落位必须隔离且可核

CEF 运行时 MUST 落 `bin/cef/` 隔离子目录（`libcef.dll` Release/`Resources/`/`locales/`/`icudtl.dat`/`*.pak`/`LICENSE.txt`），且 MUST 排除 `vulkan-1.dll` 与 `d3dcompiler_47.dll`（CEF 包内含这两个，落入搜索路径会劫持产品后端加载器）；libcef 加载 MUST 用 `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)` + `AddDllDirectory(bin/cef)` + delay-load 完整序列；下载 MUST 校验 158.0.6 标准包 sha1 `d26c98395260cec5748237018f141dbf79502b5c`；落位 MUST 接进构建（POST_BUILD）。

#### Scenario: 落位与劫持检查

- **WHEN** 产品构建完成
- **THEN** `bin/cef/` 六项 Test-Path 全过且 `vulkan-1.dll`/`d3dcompiler_47.dll` 在其中 Test-Path 全否；产品后端加载的 `vulkan-1.dll` 路径读数 ≠ `bin/cef`；run-all 两后端全绿

### Requirement: 新用例注册、既有用例换血与零回归

`TestCefWebPanel` MUST 注册四处（`--list`/`--test` 分派/`docs/testing.md`/回归清单）；`TestEditorImGuiShell` 的资产面板断言 MUST 做「语义保持、机制换 CEF 链」的换血（六组快照链断言逐组换 CEF 等价物，换锚登记 evidence）；run-all 两后端 + CoreTests + `TestImGuiAssetBrowser` + `TestEditorWindowPanel` MUST 不回归；生命周期 MUST 沿用预热基线法（spike 修订 19/20）无泄漏无残留。

#### Scenario: 用例注册可核

- **WHEN** 跑 `--list` 与读 `docs/testing.md`
- **THEN** 末行/清单 MUST 含 `TestCefWebPanel`，四处缺一判红

#### Scenario: 视觉验收可操作

- **WHEN** 主循环做 5.2 截图视觉验收
- **THEN** MUST 有三张图：① 间隔 ≥30 个回调帧的两张面板截图且帧计数器读数不同（同一张静态图判红）；② SendInput 拖拽出的浮窗截图；③ `no-cef-init` 门控下面板显式错误态截图；三张 MUST present 给用户

#### Scenario: 换血后断言仍能红

- **WHEN** 以红态门控（no-cef-init / no-vulkan-ext / 快照回退）运行 TestEditorImGuiShell
- **THEN** 换血后的断言 MUST 变红并点名对应机制；常绿判红

### Requirement: 每个回调的复制完成与诊断

成功帧 MUST 对应一次后端完成记录。动态页测试 MUST 在回调内独立比对共享源与目标纹理的条纹采样行，至少连续验证 120 次回调。失败 MUST 在原生日志和托管读数中保留回调序号和错误信息。

#### Scenario: 跳过复制却上报成功
- **WHEN** 动态页故意沿用旧纹理并继续上报成功
- **THEN** 源与目标条纹行不一致的回调被判为失败，既有条纹与错误计数检查继续执行或报告首个失败

#### Scenario: 显式失败
- **WHEN** 复制返回错误
- **THEN** 失败可从结构化报告定位到具体回调，后续成功不会抹掉证据

### Requirement: 尺寸变化与外部帧资源寿命

后端 MUST 保持目标真实所有权、避免重复创建设备和无关图的前置等待。未确认完成不得释放仍被引用的源或重新使用待执行的命令对象。

#### Scenario: 变化后再次采样
- **WHEN** 同一适配器连续收到不同尺寸的纹理
- **THEN** 旧目标引用仍然有效，D3D12 无辅助设备，Vulkan 稳态复用查询设备，两端均在回调内完成源读取

#### Scenario: 出错或提前关窗
- **WHEN** 初始化、导入或提交确认失败，或浏览器创建期间请求关窗
- **THEN** 不发布未确认的帧，不误报关停成功，也不重复释放资源

### Requirement: 输入与诊断独立于页面标题

输入目标 MUST 以稳定身份识别，隐藏或失焦时取消输入。常驻回调统计 MUST 有界。

#### Scenario: 切换页签
- **WHEN** 面板隐藏后重新显示
- **THEN** 隐藏期间取消输入、通知浏览器隐藏，重新显示时允许重绘和再次聚焦

### Requirement: CEF 面板只通过通用渲染契约交付帧

CefWebView MUST 自行解释回调、组织图复制、管理目标复用、确认完成并发布帧。MUST NOT 通过专用落点、后端私有头、具体实现转型、友元、设备指针或私有队列绕过公开接口。业务诊断和测试构造 MUST 与通用渲染设施隔离。

#### Scenario: 动态页和正常编辑器

- **WHEN** 动态页运行逐回调验证，随后以普通编辑器模式运行
- **THEN** 测试仍独立比对每次回调源和目标的条纹行，连续至少 120 次且一致率 100%。普通模式不执行条纹读回，不要求测试设施或远程调试端口

#### Scenario: 成功计数无法掩盖旧帧

- **WHEN** 测试设施在第 45 次回调起省略实际复制并模拟正常完成信号，直至源行发生变化
- **THEN** 测试因源与目标像素不同报告具体失败回调，不能仅因计数不足、面板未启动或其他错误满足负例

#### Scenario: 变更尺寸期间失败

- **WHEN** 新尺寸纹理导入或复制失败，旧目标仍被持有
- **THEN** 不发布失败帧，不更新已发布目标的尺寸或适配器。旧引用保持有效，后续成功不能擦除首错和对应回调序号
