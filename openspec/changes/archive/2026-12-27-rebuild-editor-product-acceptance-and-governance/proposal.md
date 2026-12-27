# Proposal: Rebuild Product-Level Editor Acceptance Harness and Measure-First Governance (`ED-02`)

## Why

即使修复了 `ED-01` 中的运行时缺陷，若验收体系仍停留在“温室测试器 `GPUBackendTester` 合成输入 + `--headless 5` 只看退出码 + 复审把交互丢进 `Unverified` 就签 `PASS`”，类似“测试全绿但产品不可用”的事故仍会反复出现。结合对抗复审结论，产品级验收与工程治理必须解决以下 5 个机械性根因：

1. **纯净环境长帧门禁缺失**：旧 `check_editor_launcher.py` 继承宿主环境变量、只跑 5 帧、无 `steadyMaxFrameMs` 与稳态每帧日志增量门禁，也未校验无故启动重编与原子程序集新鲜度。
2. **Win32 `PostMessage` 与 `PrintWindow` 不可用于真实 GLFW/DXGI flip 验收**：`WindowSystem` 的鼠标回调调用 `glfwGetCursorPos`（读取物理鼠标），`PostMessage` 会瞬移点击坐标；`PrintWindow` 在 D3D12 flip 交换链上易返回白窗。真实桌面交互验收必须使用真前台 `SendInput`（锁屏时明确返回 `ENVIRONMENT_BLOCKED` 退出码 `3`）与引擎 GPU 镜像读回（`ui-screenshot` / Play 窗 WGC 或后端读回）。
3. **非诊断态观测通道存在 1000ms 竞态与硬编码按钮坐标隐患**：`ImGuiEditorShell` 在非诊断态每 1000ms 才写读数，且 `ui-query` 缺少 `shell_scene_rt`/`scene_selection`/`scene_play`/`dpi_scale` 与 Inspector 控件矩形。
4. **双后端交互与次级视口验证缺口**：需要直接对 `CascadedEditor.exe` 在 **Vulkan 与 D3D12** 上跑通真实用户操作闭环（默认尺寸 → 最大化 → 最小化/恢复 → 自定义缩放 → 真实键鼠点选/Gizmo/漫游 → 真实 Play 窗按键/缩放/OS `X` 关窗与停止 → 关键态看图核对 → 零残留退出）。
5. **排障纪律与双门禁复审规则未制度化**：需要把“先测后读（Measure First）”排障红线，以及互不冲突的“无人值守门禁（零可见窗）”与“真实桌面交互门禁（解锁桌面必跑，否则标 `PENDING_INTERACTIVE_DESKTOP_VERIFY`，严禁签 `PASS`）”写进 `AGENTS.md` 与 `docs/unattended-batch-guide.md`。

## What Changes

1. **升级 `Tools/check_editor_launcher.py` 静默门禁（全量 `require()`，通过 `python -O` 校验）**：
   - 子进程强制剥离全部 `CASCADED_*` 环境变量，在 **Vulkan 与 D3D12** 上运行 `--headless 15` 与 `--headless 35`。
   - 硬性断言：`boundFrames=35`、`steadyMaxFrameMs < 200ms`（RelWithDebInfo）/ `< 500ms`（Debug）、每帧稳态日志增量 `(bytes_35 - bytes_15) / 20 < 256 B/帧`、总日志 `< 64 KiB`、慢帧看门狗低阈值（`CASCADED_EDITOR_SLOW_FRAME_MS=1`）必触发且含 C++/C# 分段、零无故启动 `dotnet` 重编与零 `.cascaded/` 改动、原子新 `GameScripts.dll` 优先、零弹窗、零残留进程、零 `tmp/` 泄漏。
2. **新增 `Tools/check_editor_launcher.py --interactive` 真实桌面验收模式（Vulkan 与 D3D12 双后端）**：
   - 使用结构化 `ui-query` 扩展（在保持 `FrameDiagnostics=0` / CDP 关闭的前提下暴露 `shell_scene_rt`、`scene_selection`、`scene_play`、`dpi_scale` 与关键控件矩形，状态变更即时刷新读数）+ `ui-screenshot` GPU 离屏镜像，杜绝 `PrintWindow` 与坐标硬编码。
   - 使用真前台 `SendInput`（硬件扫描码 + `GetForegroundWindow()` 强校验；若桌面锁屏或抢不到前台则返回退出码 `3` `ENVIRONMENT_BLOCKED` 并在 `finally` 还原鼠标位置）。
   - 完整走通真实用户路径：默认尺寸 → 最大化（≤ 1s 跟随）→ 最小化/恢复 → 自定义尺寸 → 真实左键点选（验证 Gizmo 与选中变更）→ 右键拖拽漫游/滚轮缩放/`F`/`W`/`E`/`R` → 进入试玩并聚焦 `"C# 场景窗口"` 注入真实 `W`/`Space` 键 → 缩放 Play 窗 → 分别验证 OS `X` 按钮与「停止」按钮退出试玩（覆盖 D3D12 关窗修复）→ 导出关键态 PNG 供视觉核对 → 原场景文件零改动、关窗零残留。
   - 为 `--interactive` 每类关键断言构造明确红态自检证明。
3. **工程规范与复审制度落地**：
   - 修订 `AGENTS.md`、`docs/unattended-batch-guide.md` 与 `docs/testing.md`，固化“先测后读（Measure First）”排障纪律、双层验收门禁（无人值守门禁 vs 真实桌面交互门禁）、关键态看图核对以及复审者独立对抗性黑盒用例要求。

## Non-goals

- 不删除或推翻底层确定性测试（`CoreTests`、`Math3DTests`、`Jolt` 测试、Vulkan/D3D12 同步与读回测试）。
- 不在 `--suite quiet` 或无人值守默认路径中弹出可见窗口。

## Capabilities

### New Capabilities
- `editor-interactive-acceptance`: 定义直接面向产品可执行程序 `CascadedEditor.exe` 的纯净环境长帧稳态/日志门禁、双后端真实前台 `SendInput` + GPU 读回桌面交互验收剧本，以及“先测后读 + 双门禁复审”工程规范。

## Impact

- **验收与诊断通道**：`Tools/check_editor_launcher.py`、`Scripting/Managed/Editor/{EditorService.cs,ImGuiEditorShell.cs,EditorSceneDocument.cs}`、`IMGUIContext/IMGUIContext.cpp`（仅扩展只读结构化查询字段与即时读数刷新，不改变 ABI 与封装边界）。
- **规范与文档**：`AGENTS.md`、`docs/unattended-batch-guide.md`、`docs/testing.md`、`docs/ROADMAP.md`。
