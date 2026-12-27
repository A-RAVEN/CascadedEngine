## 1. 现状核查与红态基线

- [ ] 1.1 [P] [US1] 审计 `IMGUIContext/IMGUIContext.cpp` 的 `Initialize`、`Release`、`ReleaseViewportContext` 及 `TestContext` 关停序，定位空指针/部分初始化失败脆弱点。
- [ ] 1.2 [P] [US1] 在 `Test/GPUBackendTester` 编写 `TestImGuiTeardown`（覆盖未初始化/重复清理、无效主窗口部分初始化失败、主窗口正常关停、多视口次级平台视口直接关停与视口池清空断言），在加固前运行记录红态基线。

## 2. IMGUIContext 退出防御加固

- [ ] 2.1 [US1] 加固 `IMGUIContext::Initialize`（参数校验与中途失败回滚）、`IMGUIContext::Release`（`p_WindowSystem` 与视口指针空保护、幂等清理）与 `IMGUIContext::ReleaseViewportContext`（空保护与安全归还），并暴露只读 `IsViewportPoolEmpty() const` 查询。

## 3. 双后端专项验证、文档同步与编译验证

- [ ] 3.1 [US1] 在 Debug 与 RelWithDebInfo 下分别对 Vulkan 与 D3D12 运行 `TestImGuiTeardown`（确认 4 条路径全通、视口池清空、OS 窗口计数恢复基线、Vulkan 验证层 0 错），并复跑 `TestImGuiBinding`、`TestImGuiDockingSceneView`、`TestImGuiMultiViewport` 与 `python Tools/run_gpu_regression.py`。
- [ ] 3.2 [US1] 同步更新 `openspec/specs/editor-imgui-framework/spec.md`、`docs/testing.md`、`docs/ROADMAP.md` 与 `docs/backlog.md`（移出 2026-12-17 ImGui 退出清理遗留项）。
- [ ] 3.3 [US1] 编译验证与修复：运行 `build.bat --offline-fetch --with-tracy --render-fixtures`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
