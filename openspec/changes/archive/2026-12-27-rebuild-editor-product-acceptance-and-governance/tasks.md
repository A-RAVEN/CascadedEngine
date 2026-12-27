# Tasks: Rebuild Product-Level Editor Acceptance Harness and Measure-First Governance (`ED-02`)

## 1. 结构化观测通道与零硬编码坐标就绪
- [x] 1.1 在 `Scripting/Managed/Editor/ImGuiEditorShell.cs`、`EditorSceneDocument.cs` 与 `EditorService.cs`（配合 `IImGui::LastItemRect` 与 `IMGUIContext::AnswerAgentQuery`）扩展 `ui-query` 只读字段（`shell_scene_rt`、`scene_selection`、`scene_play`、`dpi_scale`、`inspector_run_rect`、`inspector_stop_rect`），并在状态/尺寸变更时即时刷新读数（保持 `FrameDiagnostics=0` / CDP 关闭零行为影响）。

## 2. 升级 `Tools/check_editor_launcher.py` 静默纯净门禁与真实桌面 `--interactive` 模式
- [x] 2.1 升级 `Tools/check_editor_launcher.py` 默认静默模式：子进程剥离全部 `CASCADED_*` 环境变量，覆盖 Vulkan & D3D12 双后端 `--headless 15` vs `--headless 35`（`steadyMaxFrameMs`、稳态每帧日志增量 `< 256 B/帧`、总日志 `< 64 KiB`）、`CASCADED_EDITOR_SLOW_FRAME_MS=1` 慢帧看门狗自检、零无故启动重编与零 `.cascaded/` 改动、原子新 `GameScripts.dll` 优先、零弹窗/零残留/零 temp 泄漏，全量使用 `require()` 通过 `python -O`。
- [x] 2.2 实现 `Tools/check_editor_launcher.py --interactive` 真实桌面验收模式（支持 `--backends vulkan d3d12`）：真前台 `SendInput`（锁屏/无法置前台返回退出码 `3` `ENVIRONMENT_BLOCKED`，`finally` 还原鼠标）、`ui-query` + GPU `ui-screenshot`（无 `PrintWindow` / 无硬编码坐标），完整验证默认尺寸 → 最大化（≤ 1s）→ 最小化/恢复 → 自定义尺寸 → 真实左键点选（Gizmo 可见）/右键漫游/滚轮/热键 → 真实 Play 窗 `W`/`Space` 按键、缩放与 OS `X` / 「停止」双路径关闭 → 导出关键态 PNG 供视觉核对 → 原场景零改动与零残留，并完成红态反例验证（`--simulate-blocked` 退出码 `3`）。

## 3. 工程规范与文档同步
- [x] 3.1 更新 `AGENTS.md`、`docs/unattended-batch-guide.md` 与 `docs/testing.md`：固化“先测后读（Measure First）”排障红线、无人值守门禁 vs 真实桌面交互门禁（`PENDING_INTERACTIVE_DESKTOP_VERIFY`）双层规则、关键态视觉核对与复审对抗性黑盒用例要求。

## 4. 全量验证、视觉核对与归档
- [x] 4.1 构建 RelWithDebInfo `--render-fixtures` 与 Debug `--render-fixtures`，运行双配置 `python -O Tools/check_editor_launcher.py`、双后端 `python -O Tools/check_editor_launcher.py --interactive`（并实际读取导出关键态截图确认视觉与布局）、`CoreTests`、`check_interface_encapsulation.py` 与 `run_gpu_regression.py`。
- [x] 4.2 写入 `evidence/verification.md`，同步 `openspec/specs/editor-interactive-acceptance/spec.md` 与 `docs/ROADMAP.md`，通过 `openspec validate --all` 与 `python -B Tools/check_roadmap.py` 后归档并独立提交。
