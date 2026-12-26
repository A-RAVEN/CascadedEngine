# cef-osr-spike Specification

## Purpose

本能力是 CEF 加速离屏渲染探针的验收规范，由 `cef-accelerated-osr-spike` 实测钉死并随该 change 归档：规定探针经 windowless 加速离屏取自真实时的帧形态读数、D3D12 直开共享句柄与 Vulkan 导入外部内存两条每帧拷贝通路、CEF 与引擎的适配器一致性、以配置帧率间隔预算为锚的性能判据，以及生命周期、前端回归与运行时落位的判据。探针源码在 `Test/CefOsrSpike/`（根 `CMakeLists.txt` 用 `option(CEF_OSR_SPIKE ... OFF)` 门控，默认不进构建），CEF 运行时落位 `out/cef-spike/` 与产品 bin 隔离；验证口径是 headless 结构化读数（写死采样点、页内帧计数器、p95 分布）加自检门控红态。产品化集成——接入引擎渲染后端、输入转发、多面板并发——**不在本能力内**，由后续产品化 change 另立规范。

> 通用约定：① 测试页 = design D1a 定义的动态页（底色 #0000FF、四角写死色块 左上#FF0000/右上#00FF00/左下#FFFF00/右下#FF00FF、rAF 动画色带 + 页内帧计数器）；采样点 = 中心 + 四角块中心共 5 点（写死）。② 帧率锚 = 探针显式设置的 `windowless_frame_rate`（默认 60，出处：本机显示器实测刷新率 + Vuplex 默认目标 60fps；帧间隔预算 = 1000ms ÷ 该值）。③ 所有 p95 判据的最小样本数 = 120 帧（60fps × 2 秒，由帧率锚算出；样本不足判红）。④ 「自检门控」= 探针实现的命令行开关，tasks 1.1 逐一点名。
## Requirements
### Requirement: CEF 宿主必须经加速离屏拿到实时帧并实测帧形态

探针 MUST 以 windowless + `shared_texture_enabled=1` 建 CEF 浏览器（Alloy 风格），MUST 显式设置 `windowless_frame_rate`（不设则 CEF 默认 30，见 design D5 的源码依据），MUST 在 `OnAcceleratedPaint` 回调内实测并记录：`info.format`、`shared_texture_handle` 值、`ID3D11Texture2D::GetDesc()` 的格式/尺寸/`MiscFlags`（`D3D11_RESOURCE_MISC_SHARED_NTHANDLE` 是否置位）、`QueryInterface(IDXGIKeyedMutex)` 结果。帧消费 MUST 遵守回调内契约：打开→拷贝→等完成全部在回调返回前做完，MUST NOT 缓存句柄跨帧使用。

#### Scenario: 加速帧到达且形态被记录

- **WHEN** 探针加载动态测试页并收到 ≥120 个加速回调
- **THEN** 读数文件 MUST 含 format/句柄值/纹理描述/键控互斥体查询结果四项实测值与 `windowless_frame_rate` 设置值；缺一项判红；回调数 <120 判红（说明没出帧）

#### Scenario: 帧新鲜度可判（句柄缓存红态的前提）

- **WHEN** 探针逐帧读回自有纹理的 5 个采样点与动画色带位置
- **THEN** 每帧读回内容 MUST 与页内帧计数器指示的当前帧一致；**红态：门控 `cache-handle` 把第一帧句柄/内容缓存复用时，探针 MUST 检出「读回帧计数器停滞」并显式报错——静态缓存帧无法伪造帧计数器，缓存必被抓获**

#### Scenario: CPU 回退可识别

- **WHEN** 以 `shared_texture_enabled=0`（门控 `no-shared-texture`）运行对照组
- **THEN** MUST 只收到 `OnPaint`（CPU 位图）且探针如实记录走的是哪条路；MUST NOT 把 CPU 位图当加速帧计入

### Requirement: D3D12 后端必须能直开 CEF 共享句柄并每帧拷贝

MUST 用 `ID3D12Device::OpenSharedHandle` 直开 CEF 句柄，MUST 在拷前逐项校验（尺寸/格式/单 mip/单 array；**目标**纹理无 simultaneous-access），MUST 用 `COMMON↔COPY_SOURCE` 屏障 + `CopyResource` 拷到自有纹理，同步用 fence CPU 等完成。**源纹理（CEF 的 D3D11 共享纹理）带 `ALLOW_SIMULTANEOUS_ACCESS` 是 D3D11→D3D12 互操作的平台常态**（D3D11 共享资源按同时可访问处理）：MUST 记录该标志并按 simultaneous-access 规则处理（源全程 COMMON 态），MUST NOT 因该标志拒绝。D3D11On12 只作直开失败时的备选路径，MUST NOT 作为前提。

#### Scenario: D3D12 每帧拷贝跑通

- **WHEN** 动态测试页连续运行至 ≥120 个回调
- **THEN** 每个回调帧的自有纹理 5 采样点 MUST 与页面当前帧一致（含动画色带位置），一致率 = 100%（分母 = 实际回调数，≥120）；任何一帧打开/拷贝失败 MUST 显式报错点名帧号与 HRESULT 原文，MUST NOT 黑图静默

#### Scenario: 校验拦截异形纹理

- **WHEN** 门控 `multi-mip-texture` 喂一个真实多 mip 的 D3D11 纹理描述（D3D11 共享纹理强制 MipLevels=1——多 mip+共享组合被 `CreateTexture2D` 以 `E_INVALIDARG` 拒绝，属平台硬限制，故门控用非共享真实纹理的描述喂校验层，不要求真实共享句柄）
- **THEN** 探针 MUST 在校验处拒绝并点名哪一项不符；MUST NOT 直接拷贝

### Requirement: Vulkan 后端必须能导入 CEF 共享句柄并每帧拷贝

MUST 用 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT` 导入：`vkGetMemoryWin32HandlePropertiesKHR` 取内存类型位并与镜像需求取交集、dedicated 分配 + `ImportMemoryWin32HandleInfoKHR`；镜像参数 MUST 为 `B8G8R8A8_UNORM`/`R8G8B8A8_UNORM` + `OPTIMAL` + 仅 `TRANSFER_SRC` + `EXCLUSIVE` + 单 mip 单层；源布局 MUST 用 `GENERAL` 配 `VK_QUEUE_FAMILY_EXTERNAL` 所有权取得/释放；每帧重开导入、MUST NOT 按句柄缓存。

#### Scenario: Vulkan 每帧导入拷贝跑通

- **WHEN** 动态测试页连续运行至 ≥120 个回调
- **THEN** 每个回调帧的自有镜像 5 采样点 MUST 与页面当前帧一致，一致率 = 100%；`memory_type_bits` 交集 MUST 非 0（为 0 时 MUST 显式报「内存类型位交集为空」并列出两侧位掩码——该故障形态见 godot-cef #162 排查记录）；导入失败 MUST 报原始返回码，MUST NOT 黑图静默

#### Scenario: 每帧重开与池化导入对照

- **WHEN** 两种导入策略（定义见 design D4）各运行至 ≥120 个回调
- **THEN** 两份帧率/耗时实测值 MUST 都落读数文件（对照结论供产品化选型，不设优劣判据）

### Requirement: 适配器一致性必须钉死且错配可判

探针 MUST 导出 `NvOptimusEnablement=1` 与 `AmdPowerXpressRequestHighPerformance=1`，MUST 给 CEF 子进程传 `--gpu-vendor-id`/`--gpu-device-id`（D3D12 侧取自设备 LUID 的 DXGI 比对；Vulkan 侧取 `vkGetPhysicalDeviceProperties2` 的 vendor/device id）；CEF 报告的 GPU 与引擎设备适配器不同 MUST 显式报错。

#### Scenario: 同适配器确认

- **WHEN** 探针启动完成
- **THEN** 读数 MUST 含 CEF GPU 进程的 vendor/device id 与引擎设备的 vendor/device id，两者相等；不等则 MUST 显式报错（含两侧 ID），MUST NOT 继续出黑图（依据：godot-cef #117 的真因是 Optimus 抢适配器）

#### Scenario: 错配可判红

- **WHEN** 门控 `wrong-gpu-id` 故意传错误的 device id
- **THEN** 探针 MUST 在启动期检出两侧 ID 不等并显式报错；MUST NOT 静默继续

### Requirement: 性能判据锚定配置帧率的间隔预算

探针 MUST 先实测显示器刷新率落盘，再以 `windowless_frame_rate`（默认 60）的间隔预算为锚：动态测试页连续运行至 ≥120 个回调，加速回调间隔 p95 ≤ 2×预算；回调内「打开+拷贝+等待」p95 ≤ 1×预算。CPU 位图路同条件测帧率与单次拷贝耗时，只记录不判。

#### Scenario: 跟得上帧流

- **WHEN** 动态测试页连续运行至 ≥120 个回调
- **THEN** 回调间隔 p95 与回调内耗时 p95 两个读数 MUST 落盘且满足上述界限；超界判红并附实测分布；样本 <120 判红（依据推导：回调内契约下超过 1 个预算必然跟不上帧流；`windowless_frame_rate` 不设会被 CEF 默认 30 锁节奏，见 design D5）

#### Scenario: CPU 对照只记录

- **WHEN** CPU 位图路同条件运行至 ≥120 帧
- **THEN** 帧率与单次拷贝耗时 MUST 落盘（不设判据；「CPU 路是否实时」交 7.1 用户裁定，本 spike 不下结论）

### Requirement: 生命周期、前端回归与打包必须实测留证

浏览器实例创建/销毁循环、杀渲染进程、页面崩溃三组操作（次数为探针命令行参数，默认 20/3/1，工程取值非性能判据）后 MUST 无进程残留（进程数回基线；渲染进程按命令行 `--type=renderer` 识别）且探针主进程 `GetProcessHandleCount` 无净增长。**基线取点 = CEF 初始化并完成 1 次预热创建/销毁之后**（预热吸收一次性懒分配——apply 实测首轮 +198 句柄、shutdown 后残留 +71 均为一次性成本，逐轮读数 15→20 零增长证明收敛；真·逐轮泄漏在预热后仍线性现形）；终态取点 = CefShutdown 完成后。前端回归 MUST 用探针现渲现落盘的 WebView2 基准（不依赖 `TestImGuiAssetBrowser`）：D1a 测试页静态帧 + assets.html 静态副本（内嵌假数据、不依赖活服务）各比对一次；比对当天 MUST 记录 WebView2 运行时版本。`libcef.dll`+Resources/locales/.pak MUST 落位到 `out/cef-spike/`（与产品 bin 隔离）、LICENSE.txt MUST 随包、首启缓存目录落点 MUST 记录；落位后现有 run-all MUST 仍全绿。

#### Scenario: 生命周期无残留

- **WHEN** 执行完三组破坏性操作
- **THEN** 进程列表与主进程句柄计数前后对比 MUST 无净增长；有残留 MUST 列出进程名/PID 判红

#### Scenario: 前端纯色采样点全等

- **WHEN** CEF 与 WebView2 各渲同一比对页一帧
- **THEN** 5 个写死采样点（纯色区）逐点 MUST 精确相等；不等判红并附双图。文本/抗锯齿区差异像素比例 MUST 落盘；比例 >0 时结论文件 MUST 写明比例与裁定理由，MUST NOT 静默略过

#### Scenario: 落位隔离不污染产品

- **WHEN** CEF 运行时落位完成
- **THEN** `out/cef-spike/` MUST 含 libcef.dll/Resources/locales/LICENSE.txt（逐条 Test-Path）；产品 bin 目录 MUST NOT 出现 `vulkan-1.dll`/`d3dcompiler_47.dll` 新增；现有 run-all MUST 仍全绿

### Requirement: 加速探针逐回调核对并保留分母

独立探针 MUST 以与读回结果无关的页面阶段界定采样，保留每次回调和关联证据，逐帧核验页面预期。无法可靠关联时不得判为一致。

#### Scenario: 首帧错误

- **WHEN** 测量已开始，首个回调仅一个角颜色不符，随后 120 次正确
- **THEN** 分母为 121，失败为 1，保留原始帧及耗时，不能报告百分百一致

#### Scenario: 重复帧

- **WHEN** 页面已更新而回读短时重复，或页面尚未更新且内容合法重复
- **THEN** 按发布与回调关联区分，前者检出旧图，后者按实际预期核对，长期缓存反例继续失败

#### Scenario: 计数与计时

- **WHEN** 连续测量两个加速路径的本地动态页
- **THEN** 各自至少 120 个真实回调，五点与色带全部一致方能宣称通过。N 个回调有 N−1 个相邻间隔，按原预算分别复核间隔和回调内耗时，受控单帧测量不替代连续测量

#### Scenario: 独立发布和回调交付

- **WHEN** 探针验证连续动态页面
- **THEN** 应从该回调独立的源数据关联唯一页面发布，另行核对待测后端读回，不从目标条码或通知时刻反推期望。关联缺失、冲突与失败计入分母，不能从回调交付一致推断 JS 最新状态或每次发布均送达。
