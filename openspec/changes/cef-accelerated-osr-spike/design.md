# Design: cef-accelerated-osr-spike

> 依据：`evidence/调研-cef加速离屏.md`（CEF 接口/分发/风险，带来源 URL）、`evidence/调研-godot-cef先例.md`（唯一开源先例的实现细节与坑，带文件/行号）。本设计只引用这两份已核实材料与平台文档，不凭空造参数。

## D1 探针形态：独立最小程序，不进产品构建

- 探针是一个独立的 C++ 控制台程序（源码放 `Test/CefOsrSpike/`），直接链 `libcef_dll_wrapper` + D3D12/Vulkan SDK。
- **登记方式（本仓库是显式登记制，根 `CMakeLists.txt` 只显式 `add_subdirectory`、`build.py` 不带目标时编译全部目标）**：在根 `CMakeLists.txt` 加 `option(CEF_OSR_SPIKE "构建 CEF OSR spike 探针" OFF)`，仅当 ON 时 `add_subdirectory(Test/CefOsrSpike)`。默认 OFF ⇒ 默认构建不含探针。**启用方式（修订：build.py 不转发 `-D`，design 初版写的「经 build.py 的 cmake 配置通道」不存在）**：option 旁加环境变量桥——`if(DEFINED ENV{CEF_OSR_SPIKE}) set(CEF_OSR_SPIKE $ENV{CEF_OSR_SPIKE})`，启用 = `$env:CEF_OSR_SPIKE='ON'; python build.py --config Debug --configure`，不改 build.py。探针统一用 Debug 预设（apply 实测：不带 `--config` 会触发 x64-relWithDebugInfo 全量重配，撞本机 VS18 工具链混用——cl 14.44 配 VS18 的 14.50 link，TryCompile 失败；属既有环境问题，与本 change 无关）。
- **探针与 CEF 运行时落独立目录 `out/cef-spike/`，与产品 bin（`out/build/<预设>/bin`）隔离**。理由（实测风险）：CEF 分发含 `vulkan-1.dll` 与 `d3dcompiler_47.dll`，而现有 `VulkanRenderBackend.dll` 导入 `vulkan-1.dll`、`D3D12RenderBackend.dll` 导入 `D3DCOMPILER_47.dll`，Windows 加载器先搜 exe 目录——落进共用 bin 会劫持现有后端的加载器与着色器编译器，且 spike 自己的 Vulkan 结论也会在 CEF 的 loader 下测出、不可迁移。回归验收：探针落位后现有 run-all 仍全绿。
- 不选「塞进 GPUBackendTester」：CEF 要拉多个子进程、自带消息循环与 GPU 进程，混进测试器会把环境守卫/进程模型搅浑；独立程序炸了也不影响现有测试。
- 不选「%TEMP% 一次性脚本」：spike 代码是产品化 change 的直接参考（参数组合、屏障序列），必须入库留痕。
- CEF 二进制：下载脚本写死 `158.0.6`（依据：调研实测的最新稳定分支，Chromium 158.0.8127.89），从 `cef-builds.spotifycdn.com` 下载（已实测直连可下、支持分段续传），按索引里的 sha1 校验，解到 `out/cef/`（构建产物目录，已 gitignore，不入库）。

## D1a 测试页与驱动（判据可操作的前提）

- 探针自带**动态测试页**（内嵌 HTML，不依赖任何外部服务）：底色写死 `#0000FF`；四角各一个写死特征色块（左上 `#FF0000`、右上 `#00FF00`、左下 `#FFFF00`、右下 `#FF00FF`）；一个 JS `requestAnimationFrame` 驱动的动画色带（每帧改变位置与颜色相位）+ 页内帧计数器 DOM。动画由页面自己产生 ⇒ 「连续滚动/连续新帧」不需要输入转发（本 spike 不做输入转发）。
- **采样点写死**：底色中心点 + 四角块中心，共 5 点；「帧新鲜度」判据 = 读回帧的动画色带位置/页内帧计数与回调序号一致（静态缓存帧无法伪造——这是「句柄缓存红态」可构造的前提）。
- 前端回归用的第二份页面：`assets.html` 的**静态副本**（内嵌假数据、去掉「连接状态」依赖，放探针资源目录）——现有 assets.html 依赖活编辑器服务（CEF 探针没有服务只会显示「未连接」），不能直接用作比对页。

## D2 帧消费契约（从 godot-cef 继承的硬约束）

- **回调内完成**：`OnAcceleratedPaint` 返回后帧即失效——「打开句柄→拷贝到自有纹理→等完成」必须在回调内做完；不许「先存句柄稍后上屏」（godot-cef 第一版这么写，被判定契约违规整体重写）。
- **每帧重开句柄，绝不按句柄缓存**（句柄出池复用，缓存=资源身份错误）；「每帧重开 vs 池化导入」作对照实验各测一次（Linux 侧先例后来改了复用，哪种快取决于驱动，实测再定）。
- **无 keyed mutex**：CEF 的 Windows paint-info 不提供键控互斥体，同步只能靠「回调内完成 + 外部队列族所有权转移 + 必要时跨队列 semaphore」；keyed mutex 方案从设计中删除。
- 上屏链路从「回调内已完成的自有快照」出发（三槽快照池模式可参考 `snapshot_pool.rs`，338 行纯状态机）。

## D3 D3D12 通路（直开为主线）

- `ID3D12Device::OpenSharedHandle` 直开 CEF 句柄（godot-cef 现行主线；D3D11On12 方案已被其 #253 删除，本设计不作前提，仅当直开在本机失败时作备选）。
- 屏障序列照抄 `NativeCopyList`：源 `COMMON→COPY_SOURCE→COMMON`，目标 `COPY_DEST`，一次提交；拷前逐项校验（尺寸/格式/单 mip/单 array；**目标**纹理无 simultaneous-access）。**修订（apply 实测）**：CEF 的 D3D11 共享纹理经 `OpenSharedHandle` 打开后 `GetDesc().Flags` 必带 `ALLOW_SIMULTANEOUS_ACCESS`（D3D11 共享资源按同时可访问处理，是互操作平台常态，godot-cef 的同名校验项针对的是目标纹理）——初版把它列为源纹理拒绝项是不可满足的错误假设；改为「记录该标志、源全程 COMMON 态」，其余校验项不松。
- 同步：自建 copy 队列 + fence（Signal + SetEventOnCompletion），CPU 等完成（契约要求）；记录每次等待耗时。
- 适配器：探针 exe 导出 `NvOptimusEnablement=1` / `AmdPowerXpressRequestHighPerformance=1`（.def 或 `/EXPORT:...,DATA`），并用 `--gpu-vendor-id` / `--gpu-device-id` 把 CEF GPU 进程钉到与 D3D12 设备同一适配器（LUID 比对 DXGI 枚举取 ID）。

## D4 Vulkan 通路（参数组合照抄已验证先例）

- 镜像：`B8G8R8A8_UNORM`/`R8G8B8A8_UNORM`（随 `info.format`，**不转 SRGB**）+ `TYPE_2D` + `OPTIMAL` + 仅 `TRANSFER_SRC` + `EXCLUSIVE` + mip/array=1 + `ExternalMemoryImageCreateInfo{D3D11_TEXTURE}`；先 `vkGetPhysicalDeviceImageFormatProperties2` 验 `IMPORTABLE` 与 `max_extent`。
- 内存：`vkGetMemoryWin32HandlePropertiesKHR` 取 `memory_type_bits`，与 `vkGetImageMemoryRequirements` 的 bits 取交集；dedicated 分配 + `ImportMemoryWin32HandleInfoKHR{D3D11_TEXTURE}`；导入不取得句柄所有权（不 CloseHandle CEF 的 HANDLE）。
- 同步：源布局必须 `GENERAL`（不用 UNDEFINED，会丢内容）；`VK_QUEUE_FAMILY_EXTERNAL` 做所有权取得/释放；跨队列用 `VkSemaphore`；完成 `vkWaitForFences` CPU 等。
- 我们自己的 `vkCreateDevice` 直接 enable `VK_KHR_external_memory_win32` + 建专用传输队列——godot-cef 那 1353 行 hook（为绕开 Godot 不让改设备创建）整个不需要。
- 探针的 Vulkan 设备创建参数按 Vulkan-Hpp/裸 C 写，参考 `vulkan_common.rs` 的纯 ash 实现（`submit_vulkan_copy_async` 133-335、`find_memory_type_index` 115-120，与 CEF 类型零耦合）。
- 对照实验定义：「每帧重开」= 每帧 `vkCreateImage`+分配+导入+用完销毁；「池化导入」= 复用自有**目标**镜像与内存，**源**镜像每帧重建并重新导入新句柄（修订：初版写「重新导入句柄到同一镜像」不可行——`VkImportMemoryWin32HandleInfoKHR` 只能在 `vkAllocateMemory` 时导入，新 HANDLE 无法重导入已存在的 `VkDeviceMemory`；句柄本身仍不缓存）。
- CEF 包选择（修订）：下**标准包**（370,677,054 字节，sha1 `d26c98395260cec5748237018f141dbf79502b5c`）——minimal 包（180,965,986 字节）不含 `libcef_dll_wrapper` 源码，而 wrapper 要随探针用 CMake 编。
- 落位布局（修订细化）：探针 exe 放 `out/cef-spike/bin/`，CEF 运行时放 `out/cef-spike/` 根；exe 的 `vulkan-1.dll` 走系统加载（system32），`libcef.dll` 用 delay-load + `AddDllDirectory` 从父目录加载——保证探针的 Vulkan 结论不被 CEF 自带的 vulkan-1.dll 污染（证据打印两模块真实路径）。

## D5 验收判据与数字出处（不许发明魔数）

- **回调节奏的真实来源（对抗审查实测纠正）**：CEF 离屏的合成器节奏由 `CefBrowserSettings.windowless_frame_rate` 合成，**不是显示器 vsync**——CEF 源码三处：默认 `kDefaultFrameRate = 30`（osr_util.cc）、`frame_rate_threshold_us_ = 1000000 / frame_rate` 并 `SetDisplayVSyncParameters`（render_widget_host_view_osr.cc）、`SetMinCapturePeriod(frame_rate)`（video_consumer_osr.cc）。不设这个键，回调节奏就是 33.3ms（30fps），既测不出「实时」也会让阈值卡线。
- **帧率锚**：探针 MUST 显式设 `windowless_frame_rate = 60`。出处两类：① 本机显示器实测刷新率（探针用 `IDXGIOutput::GetDisplayModeList` 实测落盘，若实测非 60 则以实测值为准并在结论注明）；② 商业先例 Vuplex 默认目标 60fps（其官方文档）。帧间隔预算 = 1000ms ÷ 该值（60 ⇒ 16.67ms），是**算出来的配置导出值**，不是设计常数。
- **跟得上帧流**：动画测试页连续运行，加速回调间隔 p95 ≤ 2×帧间隔预算。推导：间隔超过 2 个预算 = 持续掉帧 = 不满足「实时」；2× 是「允许偶发掉一帧」的容差（写进判据文本，可调）。
- **主线程开销**：回调内「打开+拷贝+等待」p95 ≤ 1×帧间隔预算。推导：D2 契约要求回调内完成，超过预算必然跟不上帧流，没有推迟余地。
- **最小样本数**：所有 p95 判据要求样本 ≥120 帧（= 60fps × 2 秒，由帧率锚算出的下限，防「0 帧时 0/0 恒真」）；样本不足判红（说明根本没出帧）。
- **CPU 位图对照**：同页面同操作测 CPU 路帧率与单次拷贝耗时，只记录不设判据（用途：产品化回退策略的实测依据，**「CPU 路是否实时」不由本 spike 下结论**，交 7.1 用户裁定）。
- **前端回归**：CEF 与 WebView2 各渲同一份页面（D1a 的动态测试页静态帧 + assets.html 静态副本），基准由探针用本机 WebView2 运行时**现渲现落盘**（不依赖 `TestImGuiAssetBrowser`——它只在内存解码、不落盘整图，且其基准页要活编辑器服务）。判据：**纯色块区采样点（D1a 写死 5 点）逐点精确相等**（纯色不受抗锯齿影响，可失败）；文本/抗锯齿区只做差异像素比例记录、不设自动判据，差异>0 时附双图+差异热区、结论文件必须写明比例与裁定理由（比对当天记录 WebView2 运行时版本——调研明写色彩管线可能需重校，故不设「零差异」这种与调研矛盾的判据）。
- **生命周期**：浏览器实例创建/销毁循环 / 杀渲染进程 / 页面崩溃三组操作后，进程数回基线、`GetProcessHandleCount`（测探针主进程）无净增长。基线取点写死：CEF 初始化完成后、首轮创建前；渲染进程识别：命令行含 `--type=renderer` 的同名子进程；CEF 子进程数量以实测落盘（不预设 3–5 这个数——调研原文是推断）。三组操作的次数（20/3/1）是**探针命令行参数**（默认 20/3/1，工程取值、非性能判据），判据本身只有「无泄漏、无残留」。

## D6 结果落点

- 实测记录按 tasks 编号命名：`evidence/<任务号>-<名>.txt`（与 tasks 头部证据清单一一对应，验收时逐条 `Test-Path`）。
- 结论三选一（通过/部分通过/失败）写进 `evidence/7.1-结论.md`（唯一结论文件），含全部实测数字与「退路是否满足用户实时裁定」的裁定项；产品化 change 的立项依据就是这份结论。
- 失败路径的归宿：哪条路为什么不通写进 `docs/failed-approaches.md`（按台账格式），防止以后重提。

## D8 风险登记（本 spike 不覆盖、产品化必须面对）

- **产品后端集成**：本 spike 用独立探针自建设备验证 API 通路；产品后端（`VulkanRenderBackendNew`）的设备创建目前**未启用** `VK_KHR_external_memory_win32`（`docs/testing.md` 已记录），D3D12 后端接入共享句柄也要动设备/队列层——两段集成风险留产品化 change。
- **每帧同步等待**：godot-cef 在回调内 CPU 等 fence、无公开 ms 数据；本 spike 的 D5 主线程开销判据就是为它量尺寸。
- **CEF 升级节奏**：稳定通道约 8 周一次评估、安全窗口约 2 周（调研 §7），产品化要把升级流程写进维护文档。

## D7 明确不做（防 scope 蔓延）

- 不做 C# 绑定 / CodeGen 接入 / ImGui 集成 / 输入转发 / 多面板 / 产品化打包安装器。
- 不动 `WebViewPanelHost`、资产面板、editor-imgui-shell 的任何产物。
- 不评估 macOS/Linux/ARM64。
