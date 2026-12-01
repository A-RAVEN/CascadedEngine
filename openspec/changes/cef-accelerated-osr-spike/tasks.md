# Tasks: cef-accelerated-osr-spike

> 验收口径：每条给「命令 / 产物 + 期望读数」，期望写死；红态存 evidence/。探针源码进 `Test/CefOsrSpike/`（根 `CMakeLists.txt` 用 `option(CEF_OSR_SPIKE ... OFF)` 门控登记，默认不进构建）；CEF 二进制解到 `out/cef/`、探针与运行时落位 `out/cef-spike/`（均 gitignore、与产品 bin 隔离）。临时文件 %TEMP% 用完即清，证据只进本 change evidence/。实现类子 agent，构建/测试/裁定主循环。
>
> 证据清单（验收逐条 Test-Path）：1.1-下载与骨架.txt、1.2-测试页与门控.txt、2.1-适配器.txt、3.1-d3d12.txt、4.1-vulkan.txt、5.1-性能.txt、6.1-生命周期.txt、6.2-前端回归.png+txt、6.3-落位.txt、7.1-结论.md。

## 1. CEF 获取、探针骨架、测试页与门控
- [ ] 1.1 下载脚本（写死 `158.0.6`、按 index.json 的 sha1 校验、解到 `out/cef/`）+ 探针骨架（`Test/CefOsrSpike/`，根 `CMakeLists.txt` 加 `option(CEF_OSR_SPIKE ... OFF)` 门控登记；windowless+`shared_texture_enabled=1`+Alloy+显式 `windowless_frame_rate`（默认 60）；`CefDoMessageLoopWork` 每帧泵；探针与 CEF 运行时落位 `out/cef-spike/`）。验收：探针跑起来收到 ≥120 个 `OnAcceleratedPaint` 回调；读数含 format/句柄值/纹理描述（格式/尺寸/MiscFlags）/键控互斥体查询/`windowless_frame_rate` 值五项（缺一项判红）；门控 `no-shared-texture` 对照组只收 `OnPaint` 且如实记录；默认构建（option OFF）成功且产物无探针 exe、`--list` 条数不变（evidence/1.1-*.txt）。
- [ ] 1.2 动态测试页（design D1a：底色 #0000FF、四角写死色块、rAF 动画色带+帧计数器）+ 自检门控组（`cache-handle`/`multi-mip-texture`/`wrong-gpu-id`/`no-shared-texture`）。验收：帧新鲜度可判——读回帧的帧计数器与回调序号一致；门控 `cache-handle` 开时探针 MUST 检出帧计数器停滞并显式报错（红态：缓存帧被当新帧静默接受判红）（evidence/1.2-*.txt）。

## 2. 适配器一致性（第一优先级）
- [ ] 2.1 探针导出 `NvOptimusEnablement=1`/`AmdPowerXpressRequestHighPerformance=1`（导出表可核）+ 给 CEF 传 `--gpu-vendor-id`/`--gpu-device-id`（D3D12 侧 LUID 比对 DXGI；Vulkan 侧 `vkGetPhysicalDeviceProperties2`）。验收：读数含两侧 vendor/device id 且相等；门控 `wrong-gpu-id` 故意传错时启动期 MUST 显式报错（含两侧 ID），MUST NOT 黑图静默（evidence/2.1-*.txt）。

## 3. D3D12 通路
- [ ] 3.1 `OpenSharedHandle` 直开 + 拷前五项校验（尺寸/格式/单 mip/单 array/无 simultaneous-access）+ `COMMON↔COPY_SOURCE` 屏障 + `CopyResource` + fence CPU 等。验收：≥120 回调帧每帧 5 采样点与页面当前帧一致（含动画色带位置），一致率 100%（分母=实际回调数）；任一帧失败报 HRESULT 原文+帧号；门控 `multi-mip-texture` MUST 在校验处拒绝并点名（evidence/3.1-*.txt）。

## 4. Vulkan 通路
- [ ] 4.1 照抄已验证参数组合导入（`B8G8R8A8`/`R8G8B8A8`+`OPTIMAL`+仅 `TRANSFER_SRC`+`EXCLUSIVE`+单 mip 单层+`D3D11_TEXTURE` 外部内存信息+dedicated 分配；源布局 `GENERAL`+`VK_QUEUE_FAMILY_EXTERNAL` 所有权转移+`vkWaitForFences` CPU 等；每帧重开不按句柄缓存）。验收：≥120 回调帧每帧 5 采样点一致率 100%；`memory_type_bits` 交集非 0（为 0 时报两侧位掩码）；导入失败报原始返回码不黑图；「每帧重开 vs 池化导入」（定义见 design D4）各 ≥120 帧对照实测落盘（evidence/4.1-*.txt）。

## 5. 性能实测
- [ ] 5.1 实测显示器刷新率落盘（`IDXGIOutput::GetDisplayModeList`）；动态测试页 ≥120 回调：加速回调间隔 p95 ≤ 2×帧间隔预算、回调内「打开+拷贝+等待」p95 ≤ 1×帧间隔预算（帧间隔预算 = 1000ms ÷ `windowless_frame_rate`；两读数+分布落盘，超界或样本 <120 判红）；CPU 位图路同条件 ≥120 帧的帧率/拷贝耗时落盘（只记录不判）（evidence/5.1-*.txt）。

## 6. 生命周期 / 前端回归 / 打包
- [ ] 6.1 浏览器实例创建/销毁 20 次 + 杀渲染进程（按 `--type=renderer` 识别）3 次 + 页面崩溃 1 次（次数为探针命令行参数，默认 20/3/1）后：进程数回基线（基线=CEF 初始化完成后首轮创建前）、探针主进程 `GetProcessHandleCount` 无净增长（有残留列进程名/PID 判红）；CEF 子进程数量实测落盘（evidence/6.1-*.txt）。
- [ ] 6.2 前端回归：探针用本机 WebView2 运行时现渲基准并落盘（记录当天 WebView2 版本），CEF 渲同页比对——D1a 测试页静态帧 + assets.html 静态副本（内嵌假数据、不依赖活服务）各一次：5 个写死采样点逐点精确相等（不等判红附双图）；文本/抗锯齿区差异像素比例落盘，>0 时结论必须写明比例与裁定理由，不静默（evidence/6.2-*.png + 6.2-*.txt）。
- [ ] 6.3 落位验证：`out/cef-spike/` 含 libcef.dll/Resources/locales/LICENSE.txt（逐条 Test-Path）、首启缓存目录落点记录、产品 bin 无新增 `vulkan-1.dll`/`d3dcompiler_47.dll`、落位后现有 run-all 两后端全绿（evidence/6.3-*.txt）。

## 7. 结论（主循环）
- [ ] 7.1 汇总全部实测写 `evidence/7.1-结论.md`（唯一结论文件）：通过 / 部分通过（只 D3D12）/ 失败 三选一 + 全部数字 + 「CPU 位图退路是否满足用户实时裁定」的裁定项与得失清单；失败路径的原因写进 `docs/failed-approaches.md`（按台账格式）。验收：结论文件存在且含三选一结论、全部 p95/帧率/耗时数字、裁定项三节，缺一节判红（evidence/7.1-结论.md）。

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
