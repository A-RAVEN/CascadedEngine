## Why

`docs/backlog.md` 2026-12-17 复审遗留项 #1 指出：尽管 P3a 已修复编辑器主窗口退出时 `IMGUIViewportContext` 池未清空与字体位图所有权问题，但 `IMGUIContext` 的退出清理仍缺少针对**独立子视口、部分初始化失败、未初始化/重复清理和句柄计数**的专项回归与防御性空指针加固（实读 `IMGUIContext/IMGUIContext.cpp:1408-1420` 与 `:1945-1954` 可见 `Release()` 对 `p_WindowSystem` 无空保护、`ReleaseViewportContext()` 对 `viewport`/`viewportContext`/`pWindowHandle` 无空保护，且 `Initialize()` 异常中途退出路径缺少回滚验证）。

## What Changes

- **加固 `IMGUIContext` 生命周期与退出防御**：
  - 在 `IMGUIContext::Release()` 中对 `p_WindowSystem`、`m_OwnedContext`、各 `ImGuiViewport` 的 `PlatformUserData` 与 `pWindowHandle` 补齐空保护，确保未初始化调用、部分初始化失败后调用、以及连续重复调用 `Release()` 均安全幂等且归还全部 `IMGUIViewportContext`。
  - 在 `IMGUIContext::ReleaseViewportContext(ImGuiViewport*)` 中补齐空指针保护并保证每个已分配的 `IMGUIViewportContext` 严格归还至 `m_ViewportContextPool`。
  - 梳理 `IMGUIContext::Initialize(...)` 中途失败时的资源清理（确保失败不遗留悬挂 `ImGuiContext`、未归还 `IMGUIViewportContext` 或已绑定的窗口回调）。
  - 提供轻量的只读状态查询（如 `IsViewportPoolEmpty()` 或等价只读查询，属于 `IMGUIContext` 自身公开健康状态而非测试专用注入），以便专项测试在无断言崩溃条件下精确验证视口池归还。
- **补齐双后端专项回归测试 `TestImGuiTeardown`**：
  - 在 `Test/GPUBackendTester` 新增独立离屏/无抢焦点专项用例，在 Vulkan 与 D3D12 上依次覆盖：① 未初始化与重复 `Release()`；② 部分初始化失败（无效主窗口）后 `Release()`；③ 正常主窗口渲染帧后关闭；④ 打开独立次级平台视口（多视口）渲染后直接 `Release()`——逐项断言 `IMGUIViewportContext` 池完全归还、句柄/窗口计数回到基线、零崩溃/断言报错，并复跑既有 `TestImGuiBinding` / `TestImGuiDockingSceneView` / `TestImGuiMultiViewport`。

## Non-goals

- 不改动 `IImGui` 或 `IImGuiUI` 的 `CA_BIND` C# 绑定签名与方法表。
- 不改变 ImGui 停靠布局、字形图集策略或 CEF 面板协议。

## Capabilities

### New Capabilities
（无）

### Modified Capabilities
- `editor-imgui-framework`: 补齐 `IMGUIContext` 未初始化/部分初始化/重复清理与多视口退出时的视口池归还和窗口清理契约。

## Impact

- `IMGUIContext/header/IMGUIContext/IMGUIContext.h`、`IMGUIContext/IMGUIContext.cpp`
- `Test/GPUBackendTester/`（新增 `ImGuiTeardownTest.inc` 并接入 `Main.cpp` / `TestSuites.inc`）
- `openspec/specs/editor-imgui-framework/spec.md`、`docs/testing.md`、`docs/ROADMAP.md`、`docs/backlog.md`
