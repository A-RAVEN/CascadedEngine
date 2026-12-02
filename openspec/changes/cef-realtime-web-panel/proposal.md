# Proposal: cef-realtime-web-panel

## 为什么

用户裁定（原话）：「要么画面做到实时，要么别做」——WebView2 离屏 + CapturePreview 的 30 帧快照方案不可用。`cef-accelerated-osr-spike` 已实测**通过**（`openspec/changes/cef-accelerated-osr-spike/evidence/7.1-结论.md`）：CEF 158.0.6 加速离屏帧在本机进入 D3D12（直开，路径 p95=1.682ms）与 Vulkan（pooled 导入，p95=0.781ms）两条通路，120 帧采样零不符、前端与 WebView2 渲染零差异、生命周期无泄漏。本 change 把这条验证过的路线产品化：ImGui 面板内嵌网页从「WebView2 快照」换成「CEF 实时帧」。

## 做什么

1. **CEF 宿主模块（C++，新模块 `CefWebView/`）**：基于 spike 探针（`Test/CefOsrSpike/`）的 CefHost 产品化——进程模型（`CefExecuteProcess` 分派 + 子进程不碰 COM）、`CefDoMessageLoopWork` 并入引擎主循环、适配器钉死（导出 Optimus/PowerXpress 符号 + `--gpu-vendor-id`/`--gpu-device-id`）、`windowless_frame_rate` 显式 60、生命周期挂引擎 Shutdown。
2. **帧通路接渲染后端**：CEF 共享句柄 → 后端纹理。D3D12：`OpenSharedHandle` 直开 + pooled 目标纹理（源 simultaneous-access 全程 COMMON）；Vulkan：启用 `VK_KHR_external_memory_win32`（产品设备当前未启用，spike D8 已登记）+ `D3D11_TEXTURE` 导入 pooled 复用。两条路都按 spike 验证过的参数组合，pooled 优先（0.781ms/帧实测最快）。
3. **C# 绑定**：CodeGen 反向接口（CEF 回调表 + 不透明 user 指针）+ 不透明句柄（浏览器实例）；C# 侧新增 `CefPanelHost`，实现与 `WebViewPanelHost` 相同的「供纹理给 ImGui SceneView」契约。
4. **资产浏览器面板切换**：`ImGuiEditorShell` 的资产浏览器纹理源从 WebView2 快照换成 CEF 实时帧；输入从 CDP 合成换成 CEF 原生 `SendMouseClickEvent`/`SendMouseWheelEvent`（cef_browser.h:760/784；坐标换算沿用主视口相对坐标系，editor-imgui-shell 修订记录 15 的教训；键盘/IME 不在本期）；oracle（details.open 等 DOM 读取）复用现有 CDP 链——CEF 开 `--remote-debugging-port`，AssetBrowserProbe 的读取逻辑零改、端点换 CEF。
5. **WebView2 快照路径退役**：`WebViewPanelHost` 的 CapturePreview 快照链路从 ImGui 面板路径移除——`WebViewPanelHost` 类与快照能力保留（真实消费者是 `TestImGuiAssetBrowser`/`TestImGuiWebViewPanel` 两个独立用例；独立 WebView2 壳窗用自己的控制器、本就不经它，不在本 change 范围）；`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 随之删除（该键全仓只有 `ImGuiEditorShell` 读，独立壳窗用写死常量 30；代码与 `CSharpHost/README.md` 配置表及第 191 行整段同批改）。
6. **打包**：CEF 运行时（libcef.dll/Resources/locales/icudtl.dat/*.pak，标准包 370,677,054 字节下载、sha1 校验）落位产品 bin 的**隔离子目录** + delay-load/AddDllDirectory（spike 验证的布局），防止 CEF 的 vulkan-1.dll/d3dcompiler_47.dll 劫持产品后端加载器；LICENSE.txt 随包。
7. **测试**：新用例 `TestCefWebPanel`（注册四处）——实时帧进 ImGui 面板（采样点+帧计数器前进）、输入经 CEF 原生接口改 `details.open`、两后端一致、run-all 不回归。

## 不做什么

- 不动独立 WebView2 壳窗（编辑器默认 UI、`TestEditorWindowPanel` 路径）。
- 不做键盘/IME 完整支持（沿用现有「键盘/IME 后续批」的遗留定位，本 change 只接鼠标移动/点击/滚轮）。
- 不做多面板并发（v1 只资产浏览器一个 CEF 面板；架构按可扩展写）。
- 不做 CEF 自动升级机制（版本写死 158.0.6，升级流程写文档）。
- 不动 editor-imgui-shell 已归档的其它面板（SceneView/Hierarchy/Console）。

## 成功判据（摘要，细节在 spec）

- 资产浏览器面板在 ImGui 壳里以 CEF 实时帧显示：帧计数器条纹逐帧前进（非快照）、5 采样点与页面一致、两后端一致。
- 真实鼠标（SendInput 链）点树折叠/滚轮滚动经 CEF 原生输入生效，输入帧号→画面反映帧号差 ≤2 个回调帧（推导：CEF 输入下一 vsync 生效 + 一帧余量；容差可调）。
- 性能：回调内「打开+拷贝+等待」p95 ≤16.667ms（锚 = `windowless_frame_rate` 60 的帧间隔预算，spike 实测 0.781–1.682ms）。
- run-all 两后端 + CoreTests 零回归；`TestEditorImGuiShell` 资产面板断言语义保持、机制换 CEF 链（换锚登记）；产品 bin 无 CEF DLL 劫持（隔离落位，含 bin/cef 内排除 vulkan-1.dll/d3dcompiler_47.dll）。

## 影响

- 新增：`CefWebView/` 模块、`Scripting/Managed/Editor/CefPanelHost.cs`、`TestCefWebPanel` 用例、CEF 下载/落位脚本（复用 spike 的，写死 158.0.6 标准包 + sha1 `d26c98395260cec5748237018f141dbf79502b5c`）。
- 改动：`ImGuiEditorShell`（资产面板纹理源与输入链）、`WebViewPanelHost`（快照链路退役标注）、根 `CMakeLists.txt`（新模块登记）、产品 Vulkan 设备创建（启用 `VK_KHR_external_memory_win32`）、`CSharpHost/README.md`（配置表）、`docs/testing.md`。
- 分发体积（实测口径）：Release-only ≈422MB（Release 334.9MB + Resources 87.4MB）；含 Debug ≈846MB（Debug libcef.dll 424.0MB）。发布只带 Release。这是用户已知的路线代价。
- 规范影响：本 change 含对已生效 `imgui-asset-browser` 的 MODIFIED（输入链 CDP→CEF 原生）；`editor-imgui-shell`（已应用未归档）的 spec 增量在其归档时同步，其用例断言换血在本 change tasks 4.2。
- 依据：`openspec/changes/cef-accelerated-osr-spike/`（结论 + 全部实测 + godot-cef/CEF 调研）。
