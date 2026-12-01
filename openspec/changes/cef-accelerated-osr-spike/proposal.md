# Proposal: cef-accelerated-osr-spike

## 为什么

编辑器面板的网页内嵌目前走 WebView2 离屏 + CapturePreview 快照（每 30 帧一张 PNG），用户裁定：**「要么画面做到实时，要么别做」**（用户原话）——快照不是可用方案。实时化的可行路线（调研证实）是换成 CEF 的加速离屏渲染：`OnAcceleratedPaint` 每帧交付 DXGI 共享 NT 句柄（D3D11 纹理），可直进渲染后端，零 CPU 回读。

但这条路的 D3D12 段连 Vuplex 都退回 CPU 位图（Vuplex 官方：加速只在 Windows+D3D11 启用，D3D12 与 macOS 退回 OnPaint），Vulkan 段没有商业先例；已知开源先例只有 godot-cef（且其 D3D12 方案中途反转过一次）。直接把产品押上去风险太大，所以先做 **spike（可行性验证）**：用最小代价真机验证「CEF 实时帧能进 D3D12 与 Vulkan 的 API 通路」（独立探针自建设备；与产品后端的集成——含本项目 Vulkan 设备尚未启用 `VK_KHR_external_memory_win32` 的事实——是产品化 change 的事），通过才立项产品化；不通过则实测 CPU 位图路并连同数据交用户裁定退路（见「成功/失败判据」）。

## 做什么

一个**纯验证性** change：写一个独立的 CEF 宿主探针（最小 C++ 程序，不进产品代码路径），真机验证八件事（依据 `evidence/调研-cef加速离屏.md` 与 `evidence/调研-godot-cef先例.md`，清单经 godot-cef 先例修正）：

1. **句柄真实性**：`OnAcceleratedPaint` 里实测 `info.format`、句柄值、`ID3D11Texture2D::GetDesc()` 的格式/尺寸/`MiscFlags`（`MISC_SHARED_NTHANDLE` 是否置位）、`QueryInterface(IDXGIKeyedMutex)` 是否为空 → 定下同步策略事实。
2. **适配器一致性（第一优先级，历史真实故障点）**：导出 `NvOptimusEnablement` / `AmdPowerXpressRequestHighPerformance` 符号 + 给 CEF 传 `--gpu-vendor-id` / `--gpu-device-id`；验证 CEF 的 GPU 进程与引擎设备同适配器；不同适配器时必须明确报错而非黑图。
3. **D3D12 直开通路**：`ID3D12Device::OpenSharedHandle` 直开 CEF 句柄 + 手写屏障 + `CopyResource` 到自有纹理，每帧跑通（godot-cef 现行主线做法；D3D11On12 仅作备选，不作为前提）。
4. **Vulkan 导入通路**：照抄已验证参数组合（`B8G8R8A8_UNORM`/`R8G8B8A8_UNORM` + `OPTIMAL` + 仅 `TRANSFER_SRC` + `EXCLUSIVE` + dedicated 分配 + 源布局 `GENERAL` + `VK_QUEUE_FAMILY_EXTERNAL` 所有权转移），验证 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT` 导入在本机 GPU 上成功；`memory_type_bits` 交集可用（godot-cef #162 栽在这）；「每帧重开 vs 池化导入」各测一次作对照。
5. **帧率与主线程开销**：同一页面分别测 CPU 位图路与加速路的帧率、单帧拷贝 + fence 等待耗时；判据推导自 vsync 间隔（见 design）。
6. **生命周期**：面板反复开关、页面崩溃、渲染进程被杀三种情况下的句柄泄漏与进程残留。
7. **前端回归**：现有 assets.html / index.html 在 CEF 宿主里渲染，与 WebView2 快照逐像素比对（颜色、字体、滚动条），预期零改动（同为 Chromium）。
8. **打包与许可证**：libcef.dll + Resources/locales/.pak 落位、LICENSE.txt 随包、首启缓存目录落点、CEF 子进程模型（3–5 个进程）行为确认。

## 不做什么

- 不改产品代码路径（不动 WebViewPanelHost / ImGuiEditorShell / 资产面板）；探针是独立最小程序。
- 不做 C# 封装、不接 CodeGen、不进 ImGui 面板（那是产品化 change 的事）。
- 不做输入转发（产品化时用 CEF 原生 SendMouse 接口，spike 只验证帧通路）。
- 不评估 macOS/Linux（本项目当前只 Windows）。

## 成功 / 失败判据（spike 的产出是「结论 + 实测数字」）

- **通过**：D3D12 与 Vulkan 两条路都能持续消费 CEF 实时帧（判据细节在 design 的 D5，锚定探针显式配置的 `windowless_frame_rate`），且前端回归特征色采样点全等 → 建议立项产品化 change。
- **部分通过**：只有 D3D12 通 → 建议产品化先做 D3D12 后端；Vulkan 面板退路（CPU 位图）的帧率/耗时实测值一并交出，**该退路是否满足用户「实时」裁定由用户在结论裁定项上拍板**（spike 不替用户下这个结论）。
- **失败**：两条路都不通或主线程开销超界 → 把 CPU 位图路的实测数据与「退回后用户得到什么、缺什么」的得失清单交用户裁定；本轮结论（哪条路为什么不通）写进 `docs/failed-approaches.md`。

## 影响

- 新增：`Test/CefOsrSpike/` 独立探针（登记进根 `CMakeLists.txt`，用 `option(CEF_OSR_SPIKE ... OFF)` 门控、默认不进构建）、CEF 二进制下载脚本（写死版本 158.0.6，校验 sha1，解到 `out/cef/`，与产品 bin 目录隔离）。
- 会改动的既有文件（如实列出）：根 `CMakeLists.txt`（登记探针子目录 + option）、`docs/failed-approaches.md`（仅失败时按台账格式追加）、本 change 自己的工件与 evidence。除此之外不动任何产品代码、测试、绑定面；回归验收：默认构建（option OFF）成功、产物无探针 exe、`GPUBackendTester --list` 条数不变、run-all 仍全绿。
- 依据文档：`evidence/调研-cef加速离屏.md`、`evidence/调研-godot-cef先例.md`（两份调研全文，含全部来源 URL）。
