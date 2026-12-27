# editor-interactive-acceptance Specification

## Purpose
定义直接面向独立编辑器产品 `CascadedEditor.exe` 的双门禁验收体系（纯净默认环境静默门禁 + 真前台 `SendInput` 与 GPU 读回的双后端真实桌面 `--interactive` 门禁），以及排障“先测后读（Measure First）”与对抗性独立复审治理规范。

## Requirements

### Requirement: 纯净环境长帧稳态、日志增量与慢帧看门狗产品门禁

`Tools/check_editor_launcher.py` 的默认静默模式 MUST 在剥离全部继承 `CASCADED_*` 环境变量的纯净环境中，对 Vulkan 与 D3D12 双后端的 `CascadedEditor.exe` 执行全量不可被 `python -O` 剥离的 `require()` 检查，覆盖 2D（`Samples/TwoPass2D`）与 3D（`Samples/PhysicsSandbox3D`）长帧稳态耗时、每帧稳态日志增量、慢帧看门狗触发自检、零无故启动重编、原子新鲜度、零弹窗、零残留进程与零临时目录泄漏。

#### Scenario: 双后端纯净 35 帧与 15 帧对照及慢帧看门狗自检
- **WHEN** 运行 `python -O Tools/check_editor_launcher.py --exe <CascadedEditor.exe>`（双配置 RelWithDebInfo 与 Debug）
- **THEN** Vulkan 与 D3D12 均以 0 可见窗通过：`boundFrames=35`、`steadyMaxFrameMs` 满足配置红线（RelWithDebInfo `< 200ms`，Debug `< 500ms`）、稳态每帧日志增量 `(bytes_35 - bytes_15) / 20 < 256` 字节/帧、`CASCADED_EDITOR_SLOW_FRAME_MS=1` 必触发含 C++/C# 分段耗时的慢帧告警、启动期 `0` 次无故 `dotnet` 构建与 `0` 处 `.cascaded/` 改动、退出后 0 残留进程与 0 临时目录泄漏

### Requirement: 真前台 `SendInput` 与 GPU 读回的双后端桌面交互验收（`--interactive`）

`Tools/check_editor_launcher.py --interactive` MUST 直接驱动真实可见的 `CascadedEditor.exe`（Vulkan 与 D3D12），使用真前台 Win32 `SendInput`（锁屏/无法置前台时显式返回退出码 `3` `ENVIRONMENT_BLOCKED` 而非假通过或退化为 `PostMessage`）、结构化 `ui-query` 实时状态查询（不硬编码按钮坐标、不开启 CDP）与 GPU 镜像截图（不依赖易在 DXGI flip 失效的 `PrintWindow`），验证完整的用户交互闭环并导出关键态截图供视觉核对。

#### Scenario: 双后端真实桌面缩放、最小化恢复、SceneView 键鼠与 Play 窗闭环
- **WHEN** 在已解锁桌面运行 `python -O Tools/check_editor_launcher.py --interactive --exe <CascadedEditor.exe> --backends vulkan d3d12`
- **THEN** 两后端均依次通过：① `dpi_scale > 0`；② 默认尺寸 → 最大化（≤ 1.0s 1:1 同步）→ 最小化 1s（无崩溃/低占用）→ 恢复 → 自定义尺寸；③ 真实 `SendInput` 左键点选实体（Gizmo 可见且选中更新）、右键拖拽旋转相机、滚轮缩放与 `F`/`W`/`E`/`R` 键；④ 进入试玩并在前台 Play 窗注入 `W`/`Space` 键、缩放 Play 窗、分别经 OS `X` 关闭与 Inspector 「停止」退出试玩（零崩溃零 UB）；⑤ `Sandbox.scene` 磁盘字节零改动、关窗后零残留进程，且导出关键态截图经视觉确认无错位/白窗

### Requirement: 排障“先测后读”与无人值守/交互双门禁治理规范

`AGENTS.md`、`docs/unattended-batch-guide.md` 与 `docs/testing.md` MUST 固化运行时排障“先测后读（Measure First）”红线、互不冲突的双门禁验收体系（无人值守静默门禁 vs 真实桌面交互门禁，后者不可用时标 `PENDING_INTERACTIVE_DESKTOP_VERIFY` 而禁止签 `PASS`），以及复审者独立对抗性黑盒测试要求。

#### Scenario: 规范文档与路线图一致性校验
- **WHEN** 检查 `AGENTS.md`、`docs/unattended-batch-guide.md`、`docs/testing.md` 与 `docs/ROADMAP.md` 并运行 `openspec validate --all` 与 `python -B Tools/check_roadmap.py`
- **THEN** 四份文档清晰无矛盾地覆盖上述规则，且校验脚本均返回 0 错误
