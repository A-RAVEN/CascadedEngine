# Tasks: cef-accelerated-osr-spike

> 验收口径：每条给「命令 / 产物 + 期望读数」，期望写死；红态存 evidence/。探针源码进 `Test/CefOsrSpike/`（根 `CMakeLists.txt` 用 `option(CEF_OSR_SPIKE ... OFF)` 门控登记，默认不进构建）；CEF 二进制解到 `out/cef/`、探针与运行时落位 `out/cef-spike/`（均 gitignore、与产品 bin 隔离）。临时文件 %TEMP% 用完即清，证据只进本 change evidence/。实现类子 agent，构建/测试/裁定主循环。
>
> 证据清单（验收逐条 Test-Path）：1.1-下载与骨架.txt、1.2-测试页与门控.txt、2.1-适配器.txt、3.1-d3d12.txt、4.1-vulkan.txt、5.1-性能.txt、6.1-生命周期.txt、6.2-前端回归.png+txt、6.3-落位.txt、7.1-结论.md。

## 1. CEF 获取、探针骨架、测试页与门控
- [x] 1.1 下载脚本（写死 `158.0.6` **标准包**（370,677,054 字节，sha1 `d26c98395260cec5748237018f141dbf79502b5c`；minimal 不含 wrapper 源码不下）、按 index.json 的 sha1 校验、解到 `out/cef/`）+ 探针骨架（`Test/CefOsrSpike/`，根 `CMakeLists.txt` 加 `option(CEF_OSR_SPIKE ... OFF)` 门控登记；windowless+`shared_texture_enabled=1`+Alloy+显式 `windowless_frame_rate`（默认 60）；`CefDoMessageLoopWork` 每帧泵；探针与 CEF 运行时落位 `out/cef-spike/`）。验收：探针跑起来收到 ≥120 个 `OnAcceleratedPaint` 回调；读数含 format/句柄值/纹理描述（格式/尺寸/MiscFlags）/键控互斥体查询/`windowless_frame_rate` 值五项（缺一项判红）；门控 `no-shared-texture` 对照组只收 `OnPaint` 且如实记录；默认构建（option OFF）成功且产物无探针 exe、`--list` 条数不变（evidence/1.1-*.txt）。
- [x] 1.2 动态测试页（design D1a：底色 #0000FF、四角写死色块、rAF 动画色带+帧计数器）+ 自检门控组（`cache-handle`/`multi-mip-texture`/`wrong-gpu-id`/`no-shared-texture`）。验收：帧新鲜度可判——读回帧的帧计数器与回调序号一致；门控 `cache-handle` 开时探针 MUST 检出帧计数器停滞并显式报错（红态：缓存帧被当新帧静默接受判红）（evidence/1.2-*.txt）。

## 2. 适配器一致性（第一优先级）
- [x] 2.1 探针导出 `NvOptimusEnablement=1`/`AmdPowerXpressRequestHighPerformance=1`（导出表可核）+ 给 CEF 传 `--gpu-vendor-id`/`--gpu-device-id`（D3D12 侧 LUID 比对 DXGI；Vulkan 侧 `vkGetPhysicalDeviceProperties2`）。验收：读数含两侧 vendor/device id 且相等；门控 `wrong-gpu-id` 故意传错时启动期 MUST 显式报错（含两侧 ID），MUST NOT 黑图静默（evidence/2.1-*.txt）。

## 3. D3D12 通路
- [x] 3.1 `OpenSharedHandle` 直开 + 拷前校验（源：尺寸/格式/单 mip/单 array/sample 严格；源 simultaneous-access 只记录并按全程 COMMON 处理——D3D11 共享互操作常态，见修订记录 18；目标纹理无 simultaneous-access）+ `COMMON↔COPY_SOURCE` 屏障（simultaneous 源保持 COMMON 直拷）+ `CopyResource` + fence CPU 等。验收：≥120 回调帧每帧 5 采样点与页面当前帧一致（含动画色带位置），一致率 100%（分母=实际回调数）；任一帧失败报 HRESULT 原文+帧号；门控 `multi-mip-texture` MUST 在校验处拒绝并点名（门控用非共享真实多 mip 纹理的描述喂校验层——D3D11 共享组合强制 MipLevels=1，平台硬限制，见修订记录 21）（evidence/3.1-*.txt）。

## 4. Vulkan 通路
- [x] 4.1 照抄已验证参数组合导入（`B8G8R8A8`/`R8G8B8A8`+`OPTIMAL`+仅 `TRANSFER_SRC`+`EXCLUSIVE`+单 mip 单层+`D3D11_TEXTURE` 外部内存信息+dedicated 分配；源布局 `GENERAL`+`VK_QUEUE_FAMILY_EXTERNAL` 所有权转移+`vkWaitForFences` CPU 等；每帧重开不按句柄缓存）。验收：≥120 回调帧每帧 5 采样点一致率 100%；`memory_type_bits` 交集非 0（为 0 时报两侧位掩码）；导入失败报原始返回码不黑图；「每帧重开 vs 池化导入」（定义见 design D4）各 ≥120 帧对照实测落盘（evidence/4.1-*.txt）。

## 5. 性能实测
- [x] 5.1 实测显示器刷新率落盘（`IDXGIOutput::GetDisplayModeList`）；动态测试页 ≥120 回调：加速回调间隔 p95 ≤ 2×帧间隔预算、回调内「打开+拷贝+等待」p95 ≤ 1×帧间隔预算（帧间隔预算 = 1000ms ÷ `windowless_frame_rate`；两读数+分布落盘，超界或样本 <120 判红）；CPU 位图路同条件 ≥120 帧的帧率/拷贝耗时落盘（只记录不判）（evidence/5.1-*.txt）。

## 6. 生命周期 / 前端回归 / 打包
- [x] 6.1 浏览器实例创建/销毁 20 次 + 杀渲染进程（按 `--type=renderer` 识别）3 次 + 页面崩溃 1 次（次数为探针命令行参数，默认 20/3/1）后：进程数回基线（基线=CEF 初始化 + 1 次预热创建/销毁后，见修订记录 20；终态取 CefShutdown 完成后，见修订记录 19）、探针主进程 `GetProcessHandleCount` 无净增长（有残留列进程名/PID 判红）；CEF 子进程数量实测落盘（evidence/6.1-*.txt）。
- [x] 6.2 前端回归：探针用本机 WebView2 运行时现渲基准并落盘（记录当天 WebView2 版本），CEF 渲同页比对——D1a 测试页静态帧 + assets.html 静态副本（内嵌假数据、不依赖活服务）各一次：5 个写死采样点逐点精确相等（不等判红附双图）；文本/抗锯齿区差异像素比例落盘，>0 时结论必须写明比例与裁定理由，不静默（evidence/6.2-*.png + 6.2-*.txt）。
- [x] 6.3 落位验证：`out/cef-spike/` 含 libcef.dll/Resources/locales/LICENSE.txt（逐条 Test-Path）、首启缓存目录落点记录、产品 bin 无新增 `vulkan-1.dll`/`d3dcompiler_47.dll`、落位后现有 run-all 两后端全绿（evidence/6.3-*.txt）。

## 7. 结论（主循环）
- [x] 7.1 汇总全部实测写 `evidence/7.1-结论.md`（唯一结论文件）：通过 / 部分通过（只 D3D12）/ 失败 三选一 + 全部数字 + 「CPU 位图退路是否满足用户实时裁定」的裁定项与得失清单；失败路径的原因写进 `docs/failed-approaches.md`（按台账格式）。验收：结论文件存在且含三选一结论、全部 p95/帧率/耗时数字、裁定项三节，缺一节判红（evidence/7.1-结论.md）。

## 修订记录（对抗审查首轮，五面 19 claim（11 blocking），主循环复核全部采纳或部分采纳，0 驳回）
1. **vsync 锚错误**（溯源-001，blocking）：CEF 离屏节奏由 `windowless_frame_rate` 合成（默认 30，CEF 源码三处），不是显示器 vsync；原阈值 2×16.67ms 恰与 30fps 节奏相等。改：探针显式设 `windowless_frame_rate`（默认 60，出处=显示器实测+Vuplex 先例），判据锚「帧间隔预算」，加最小样本数 120 帧。改前：D5「vsync 间隔实测自本机显示器…p95 ≤ 2×vsync」；改后：D5 帧率锚段+spec 性能 Requirement。
2. **「独立目标不进默认构建」无落地机制**（影响-001，blocking）：本仓库 CMake 显式登记制、build.py 默认编全部。改：D1 写明根 `CMakeLists.txt` + `option(CEF_OSR_SPIKE OFF)` 门控 + 默认构建回归验收；删 proposal 的 %TEMP% 备选。改前：「独立 CMake 目标，不进 build.py 默认构建，用单独开关构建」；改后：D1 登记方式段。
3. **CEF 运行时污染产品 bin**（影响-002，blocking）：CEF 含 vulkan-1.dll/d3dcompiler_47.dll，落共用 bin 会劫持现有后端加载器。改：落位改 `out/cef-spike/` 隔离 + spec 落位隔离 Scenario + tasks 6.3 回归验收。
4. **「不动现有文件」失实**（影响-003）：改根 CMakeLists 与 failed-approaches 是既有文件。改：proposal 影响节如实列出 + 回归验收四条。
5. **自检门控不存在**（验收-001、一致-002，blocking）：红态依赖门控但无实现任务。改：tasks 1.2 新增门控组（cache-handle/multi-mip-texture/wrong-gpu-id/no-shared-texture）+ spec 通用约定④。
6. **判据不可操作**（验收-002，blocking）：无写死色值/采样点、无滚动驱动、100% 无分母、p95 无样本数。改：D1a 动态测试页（rAF 自驱动动画+帧计数器，不需要输入转发）+ 采样点写死 5 点 + 一致率分母=实际回调数 ≥120 + p95 最小样本 120。
7. **生命周期测量不明**（验收-003，blocking）：探针无「面板」、基线/句柄计数方法未写。改：改「浏览器实例创建/销毁」、基线取点写死、句柄计数测主进程、渲染进程按 `--type=renderer` 识别、次数改命令行参数。
8. **前端零差异无基线且与调研矛盾**（验收-004、一致-003、溯源-004，blocking/misleading）：TestImGuiAssetBrowser 不落盘整图、基准页要活服务、调研明写色彩需重校、「人工裁定」是不可失败口子。改：基准由探针用 WebView2 现渲现落盘（记版本）、比对页改 D1a 静态帧+assets.html 静态副本、判据改「纯色采样点精确相等+文本区差异比例落盘写明裁定理由」。
9. **退路静默降级**（溯源-003、一致-001，blocking）：「同样实时」零证据、四处表述不一。改：删「同样实时」，统一为「CPU 路只实测、是否满足用户实时裁定交 7.1 用户裁定」，proposal 三档判据与 spec/tasks 对齐。
10. **措辞失实四处**（存在-001 misleading + 溯源未立条三处）：「Vulkan 段连 Vuplex 都退回 CPU」→「D3D12 段连 Vuplex 都退回 CPU；Vulkan 段没有商业先例」；删「唯一可行路线」的「唯一」；「只有 godot-cef 一个先例」→「已知开源先例」；「#162 栽在这」→ 改为「该故障形态见 #162 排查记录」。
11. **「进我们的后端」与独立探针不符**（一致-004，misleading）：proposal 改「进 D3D12/Vulkan 的 API 通路（独立探针自建设备）」，design 新增 D8 风险登记（产品后端未启用 VK_KHR_external_memory_win32 等集成风险留产品化）。
12. **证据命名不唯一**（存在-002，nit）：design D6 改编号命名、tasks 头部加证据清单、7.1 只用 `7.1-结论.md`。
13. **调研纪要两处自述错误**（存在-003，nit）：snapshot_pool.rs 单测 8→7；vulkan_common.rs 范围改 115-120 + 133-335/339-356。
14. **次要项一并修**：D3D11On12 写明「仅直开失败时启用」；池化导入给定义；CEF 子进程数量改实测落盘（不预设 3–5）；Vulkan 侧钉适配器补进 2.1；6.3 落位改 Test-Path 可判；7.1 改产物导向验收。
15. **下载包改标准包**（apply 期子 agent 报告，主循环裁定）：minimal 包（172.6MB）不含 `libcef_dll_wrapper` 源码，与「wrapper 随探针用 CMake 编」冲突。改前：未指定包型（此前对话曾按 minimal 的 172MB 表述）；改后：tasks 1.1 写死标准包 370,677,054 字节 + sha1 `d26c98395260cec5748237018f141dbf79502b5c`；design D4 补包选择段。不放松（下载更大但满足 wrapper 编译前提）。
16. **启用方式改环境变量桥**（同上）：design 初版「经 build.py 的 cmake 配置通道传 -D」不存在（build.py 不转发 -D）。改前：「`python build.py` 配 `-DCEF_OSR_SPIKE=ON`」；改后：根 CMakeLists option 旁加 `if(DEFINED ENV{CEF_OSR_SPIKE})` 桥，`$env:CEF_OSR_SPIKE='ON'; python build.py --configure` 启用，不改 build.py。
17. **池化导入定义纠正**（同上）：初版「重新导入句柄到同一镜像」违反 Vulkan 导入时机（只能在 vkAllocateMemory 导入）。改前：「复用自有目标镜像与内存、每帧仅重新导入句柄到同一镜像」；改后：「复用自有目标镜像与内存，源镜像每帧重建并重新导入新句柄」。另补落位布局细化（exe 在 bin/ 子目录、vulkan-1 走系统、libcef delay-load+AddDllDirectory）。
18. **simultaneous-access 校验对象纠正**（apply 实测，主循环裁定方向 A）：CEF 的 D3D11 共享纹理经 OpenSharedHandle 打开后必带 `ALLOW_SIMULTANEOUS_ACCESS`（互操作平台常态），初版把「无 simultaneous-access」列为源纹理拒绝项不可满足。改前：spec/design「拷前校验（…无 simultaneous-access）」；改后：「目标纹理无 simultaneous-access；源纹理记录该标志并按 simultaneous-access 规则处理（全程 COMMON 态），不因该标志拒绝」。不放松：尺寸/格式/单 mip/单 array 仍严格拒绝，multi-mip 红态不受影响。
19. **生命周期判据取点澄清**（apply 实测，主循环批准）：初版「结束后进程数回基线、句柄数不增」未指明取点；CEF 运行期本就保留 GPU/网络/备用渲染进程与 OSR 句柄池（CefShutdown 才统一释放），取在 shutdown 前会把运行期资源误判成泄漏。改前：取点不明（实测取在 CefShutdown 前，+333 句柄/多 1 备用 renderer 被判红）；改后：最终判据取 **CefShutdown 完成后**（与基线「CEF 初始化完成后、首轮创建前」同为静态点，像对像比较），CefShutdown 前读数保留落盘标注「仅记录」。不放松：逐轮真泄漏在 shutdown 后仍会净增长被判红；三组破坏性操作次数不变。
20. **生命周期基线加预热轮**（apply 实测，主循环裁定）：逐轮读数证明首轮 +198 句柄与 shutdown 后 +71 均为一次性懒分配（15→20 轮零增长收敛），非逐轮泄漏。改前：基线取点「CEF 初始化完成后、首轮创建前」；改后：「CEF 初始化并完成 1 次预热创建/销毁之后」（spec 同步），判据「无净增长」原文保留。不放松：真·逐轮泄漏预热后仍线性现形；预热轮不计入 20 轮操作数。
21. **multi-mip 门控形态纠正**（apply 实测，主循环批准）：D3D11 共享纹理强制 MipLevels=1（多 mip+`SHARED_NTHANDLE` 被 `CreateTexture2D` 以 `E_INVALIDARG` 拒绝，平台硬限制），初版「造多 mip 共享纹理再打开」不可实现。改前：spec「喂一个多 mip 的异形共享纹理」；改后：「喂真实多 mip D3D11 纹理描述（非共享真实纹理的 GetDesc），不要求真实共享句柄」。不放松：校验函数、拒绝条件、点名 MipLevels、红态判据全部不变（mip3 实测 exit 0）。
