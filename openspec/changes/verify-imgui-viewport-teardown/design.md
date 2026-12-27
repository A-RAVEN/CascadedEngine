## Context

`IMGUIContext` 使用 `TThreadSafePointerPool<IMGUIViewportContext> m_ViewportContextPool` 管理主视口与多视口模式下动态创建的次级平台视口上下文，并在 `IMGUIContext::Release()` 末尾通过 `CA_ASSERT(m_ViewportContextPool.IsEmpty(), ...)` 检查归还完整性。

审读 `IMGUIContext/IMGUIContext.cpp` 发现三处边界脆弱点：
1. `IMGUIContext::Release()` 在解绑窗口系统回调（`:1408-1420`）时直接解引用 `p_WindowSystem->SetWindowCloseCallback(...)`，若 `Release()` 在未 `Link()` 或 `p_WindowSystem == nullptr` 时被调用会直接空指针解引用。
2. `IMGUIContext::ReleaseViewportContext(ImGuiViewport* viewport)`（`:1945-1954`）未对 `viewport`、`viewport->PlatformUserData` 或 `viewportContext->pWindowHandle` 判空，若部分初始化失败或重复销毁视口易触发崩溃。
3. 缺少覆盖「未初始化 `Release()`」「无效主窗口部分初始化失败」「主窗口正常关停」「含次级 OS 平台视口直接关停」四条路径的双后端自动化回归用例，此前仅靠人工/主窗口退出验证。

## Goals / Non-Goals

**Goals:**
- 让 `IMGUIContext::Initialize()`（失败路径）与 `IMGUIContext::Release()`（未初始化、部分初始化、重复调用、多视口存活时调用）全部安全幂等，退出后 `m_ViewportContextPool` 必为空且窗口回调解绑干净。
- 在 Vulkan 与 D3D12 上通过独立测试进程自动验证全部 4 条退出路径、视口池归还与 OS 窗口数恢复基线，且不破坏既有 ImGui 绑定、停靠与多视口回归。

**Non-Goals:**
- 不改 `IImGui` / `IImGuiUI` 的绑定接口。
- 不修改 GLFW 底层窗口事件循环架构。

## Decisions

### 1. `IMGUIContext` 退出防御与初始化失败回滚
- `IMGUIContext::Initialize(...)`：入口先校验 `p_WindowSystem != nullptr` 且传入主窗口句柄非空；若中途任一步骤失败，回滚已创建的 `ImGuiContext`、释放已分配的主视口 `IMGUIViewportContext` 并置 `m_OwnedContext = nullptr`，避免半初始化状态残留。
- `IMGUIContext::Release()`：对 `p_WindowSystem` 判空后再清空回调；在 `ImGui::DestroyContext(owned)` 前解绑所有活跃视口的 `inputSink`；对 `m_OwnedContext == nullptr` 直接幂等返回。
- `IMGUIContext::ReleaseViewportContext(ImGuiViewport* viewport)`：若 `!viewport` 或 `!viewport->PlatformUserData` 直接返回；若 `viewportContext->pWindowHandle` 非空再清理 `m_WebWindow`/`inputSink` 并调用 `CloseWindow()`，随后归还 `m_ViewportContextPool` 并清零 `PlatformUserData`/`PlatformHandle`。
- 在 `IMGUIContext` 公开只读诊断查询 `bool IsViewportPoolEmpty() const`（直接返回 `m_ViewportContextPool.IsEmpty()`，通用健康查询、无测试专用逻辑）供宿主与测试验证关闭后池空状态。

### 2. 双后端专项回归用例 `TestImGuiTeardown`
- 以独立进程方式运行（沿用 ImGui 用例独立进程规矩，避免同进程重复初始化冲突），在 Vulkan 与 D3D12 分别执行 4 个子场景：
  1. **未初始化与重复清理**：在 `Initialize` 前调 `Release()` 两次，断言不崩且 `IsViewportPoolEmpty() == true`；
  2. **部分初始化失败**：传入空主窗口调用 `Initialize`，断言安全失败且随后 `Release()` 不崩、`IsViewportPoolEmpty() == true`、OS 窗口数不变；
  3. **正常主窗口渲染并关闭**：创建主窗口（离屏/隐藏，遵守不前置不弹窗原则）跑 2 帧后调用 `Release()`（再重复调用一次 `Release()` 验证幂等），断言 `IsViewportPoolEmpty() == true` 且窗口句柄归还；
  4. **含独立次级平台视口直接关闭**：启用 `ViewportsEnable` 并构造落在主视口外的浮窗触发 `Platform_CreateWindow` 生成次级视口（断言 `Viewports.Size >= 2` 且 `IsViewportPoolEmpty() == false`），直接调用 `IMGUIContext::Release()`，断言主/次视口上下文全部归还（`IsViewportPoolEmpty() == true`）、OS 窗口计数恢复基线且零断言/崩溃。

## Risks / Trade-offs

- **多视口测试窗口焦点干扰** → 复用既有 `TestImGuiMultiViewport` 的无抢焦点/headless 创建模式（`--headless`），并在关闭后校验窗口计数回归基线。
- **与 `IMGUIContext` 已有 `TestImGuiDockingSceneView` / `TestImGuiMultiViewport` 的兼容性** → 仅做空指针防护、失败回滚与只读 `IsViewportPoolEmpty()` 查询，不改动正常渲染与输入转发流程；验收时复跑既有 ImGui 回归确保零回归。
