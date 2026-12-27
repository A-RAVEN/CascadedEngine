# Design: Rebuild Product-Level Editor Acceptance Harness and Measure-First Governance (`ED-02`)

## Design Decisions

### D1. 纯净环境静默门禁（`Tools/check_editor_launcher.py` 默认模式）
- 所有子进程默认通过 `clean_env()` 剥离全部 `CASCADED_*` 环境变量，彻底消除“测试环境掩盖默认值缺陷”。
- **稳态每帧日志增量门禁**：在同一后端先后运行 `--headless 15` 与 `--headless 35`，以 `(bytes_35 - bytes_15) / 20.0 < 256.0`（且总输出 `< 65536` 字节）判定稳态无日志洪峰——避免旧版 `512 KiB` 总量阈值放行未修代码的漏洞。
- **稳态单帧耗时与慢帧看门狗自检**：解析 `[CascadedEditor] clean exit (... steadyMaxFrameMs=... steadyP95FrameMs=...)`，要求 RelWithDebInfo `steadyMaxFrameMs < 200ms`（Debug `< 500ms`）；并单跑一次 `CASCADED_EDITOR_SLOW_FRAME_MS=1 --headless 15`，断言 stderr 出现 `[CascadedEditor][SlowFrame]`（含 5 段 C++ 耗时）与 C# 子阶段耗时。
- **零无故重编与原子新鲜度**：校验启动 `--headless 35` 后 `<project>/.cascaded/shader-reload` 修改时间与文件集合零新增/修改，且当存在旧 `.cascaded/shader-reload` 缓存但 `out/samples/PhysicsSandbox3D/GameScripts.dll` 更新时，日志确认加载了更新的 `GameScripts.dll` 且重新编译了匹配的工程着色器。
- 全量断言继续使用 `require()`，通过 `python -O` 复验不可被优化剥离。

### D2. 结构化状态观测与零硬编码坐标（兼容 `FrameDiagnostics=0`）
- 为避免 `--interactive` 硬编码按钮像素坐标或撞上 `FrameDiagnostics=0` 的 1000ms 读数节流：
  - `ImGuiEditorShell` 在 `s_lastSceneRect`、`s_scene` 尺寸、`Document.Selection` 或 `Document.Play.Busy` 变化时立即刷新一次读数（仅在设置了 `CASCADED_EDITOR_READINGS_FILE` 时写文件，未设置时零 I/O）。
  - 扩展既有 `ui-query` 应答（`CASCADED_EDITOR_AGENT=1`，且保持 `CASCADED_EDITOR_FRAME_DIAGNOSTICS` 未设置、CDP 保持关闭）：补齐 `shell_scene_rt`、`scene_selection`、`scene_play`、`dpi_scale` 以及 `inspector_run_rect` / `inspector_stop_rect`（由 `EditorSceneDocument` 在绘制「运行」/「停止」按钮时通过 `IImGui` 记录真实屏幕矩形），彻底消除像素硬编码与 1000ms 轮询竞态。

### D3. 真前台 `SendInput` + GPU 读回的 `--interactive` 真实桌面验收（Vulkan & D3D12 双后端）
- **输入传输**：使用 Win32 `SendInput`（`MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK`、左右键、滚轮与 `MapVirtualKeyW` 硬件扫描码 `KEYEVENTF_SCANCODE`），严格经过 Win32 → GLFW → `WindowSystem` → `IMGUIContext` / `WindowImpl::keys_[]` 真实生产链路；启动前保存光标坐标并在 `finally` 还原；若 `SetForegroundWindow` 后 `GetForegroundWindow() != targetHwnd`（锁屏/无交互桌面），立刻以退出码 **`3`（`ENVIRONMENT_BLOCKED`）** 退出，绝不误操作用户窗口或假通过。
- **像素验证**：主窗口使用 `ui-screenshot`（引擎 GPU 离屏镜像 RT，Vulkan 与 D3D12 均可靠，不依赖易在 DXGI flip 失败的 `PrintWindow`）；Play 窗口使用 `Windows.Graphics.Capture`（或后端捕获）验证 `W`/`Space` 按键后画面真实变化，并将关键状态 PNG（初始、最大化、点选 Gizmo、相机旋转、试玩按键前后）写入 `tmp/interactive-shots-<backend>/` 供人工/多模态实际看图核对。
- **双后端完整用户剧本（`--backends vulkan d3d12`）**：
  1. 启动 `CascadedEditor.exe --project Samples/PhysicsSandbox3D`（纯净默认 CDP 关闭），核对 `dpi_scale > 0`。
  2. 默认尺寸 → `SW_MAXIMIZE`（≤ 1.0s 内 `shell_scene_rt` 与 `SceneView` 1:1 同步）→ `SW_MINIMIZE`（持续 1s 验证无崩溃、无 `Acquire` 报错、CPU 节流）→ `SW_RESTORE` → `SetWindowPos` 自定义尺寸。
  3. 真实 `SendInput` 左键点击 `SceneView` 实体（校验 `scene_selection` 变更 + `ui-screenshot` 出现 RGB Gizmo 像素）、右键拖拽旋转相机（前后截图显著差异）、滚轮缩放、`F`/`W`/`E`/`R` 键。
  4. 点击 `inspector_run_rect` 启动试玩 → 查找 `"C# 场景窗口"` 并置前台 → `SendInput` 发送 `W` 与 `Space` → 缩放 Play 窗 → 分别验证用 OS `X`（`WM_CLOSE`）关 Play 窗与再次「运行」后点 `inspector_stop_rect` 停止（覆盖 D3D12 `binary_semaphore` 关窗修复）→ 校验 `Sandbox.scene` 磁盘字节零改动、关主窗后零残留进程。

### D4. 规范与复审制度落地（`AGENTS.md` + `docs/unattended-batch-guide.md` + `docs/testing.md`）
- **排障“先测后读（Measure First）”红线**：遇到卡顿、无响应、缩放/输入异常等运行时故障，前 2 个动作必须采集运行时实测读数（慢帧分段日志、帧率、窗口矩形、输入到达读数），定位到具体子系统后再读源码；禁止未测量即跨多模块猜读源码，禁止对实测停滞做“可能是输出缓冲”式开脱。
- **双门禁互不冲突规则**：
  - **无人值守门禁（Always Blocking，零可见窗/零抢焦点）**：`run_gpu_regression.py`（quiet）+ `python -O Tools/check_editor_launcher.py`（纯净双后端 35 帧、`steadyMaxFrameMs`、每帧日志增量、慢帧看门狗、零无故重载）。
  - **真实桌面交互门禁（涉及窗口/输入/ImGui/编辑器/玩法交互交付必跑）**：在解锁交互桌面运行 `python -O Tools/check_editor_launcher.py --interactive`（Vulkan & D3D12）并实际查看关键态截图；若处于锁屏/无人值守环境无法获取交互桌面（退出码 `3`），禁止宣称“交互全部通过”或签发最终 `PASS`，必须显式标 `PENDING_INTERACTIVE_DESKTOP_VERIFY` 并保留单行待验命令。
- **对抗性复审要求**：双独立复审中，实现/执行复审者必须至少独立设计并验证 1–2 个原测试集之外的对抗性边界/反例场景，不得仅复跑既有绿测交差。
