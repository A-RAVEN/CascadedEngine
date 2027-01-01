# Tasks: diagnose-and-fix-editor-long-frames (`PERF-01`)

## 1. Measure First: Reproducible Baseline & Controlled Experiments

- [ ] 1.1 [US1] 新增纯标准库脚本 `Tools/check_editor_frame_pacing.py`，通过 `CascadedEditor.exe --background-input` + `CASCADED_EDITOR_SLOW_FRAME_MS=0.001`（满足 `Editor/Main.cpp:1344` `value > 0.0`，复用既有逐帧 5 段计时输出获取连续完整帧样本，杜绝阈值截断分位数）+ `CLI-01` `CommandBus` + `Profiler_Builtin.dll`（`profiler.start/stop` + `Tools/profiler_cli.py`），分别采集冷启动（前 60 帧，显式记录 CAPF 覆盖首帧号）与稳态连续运行帧耗时，输出每分钟 `>16.67ms`、`>50ms`、`>=100ms` 次数、P50/P95/P99/Max 与最慢帧 `CAPF` 区间归因（兼容 `resources` 与 `executor.resources` 标记名）。
- [ ] 1.2 [US1] 在当前基线执行三组对照实测并把原始读数写入 `evidence/baseline.md`：① 空场景 vs `PhysicsSandbox3D`（Vulkan & D3D12）；② CEF 资产页 vs 复用 `CASCADED_CEF_PANEL_URL` 空白页对照；③ 静止稳态 vs 脚本热重载 / 试玩中保存对照，逐项锁定 `Editor.ServiceTick`/`ServiceEvents`/`AdvanceScripts`/`CefPump`/`RenderDocument`/`contextWait`/`resources` 的真实根因。

## 2. Targeted Root-Cause Fixes (Zero Feature Weakening)

- [ ] 2.1 [US2] 按 1.2 实测归因优化托管主线程热点（`Editor.ServiceTick`、`Editor.ServiceEvents`、`Editor.AdvanceScripts`、`Editor.RenderDocument`）：将首帧/增量目录扫描、哈希计算、资产列表构建与构建进程启动移出主线程阻塞路径，收敛锁粒度与每帧冗余分配，保证不可变快照发布与热重载/资产重导入零竞态。
- [ ] 2.2 [US2] 按 1.2 实测归因优化 `Editor.CefPump` 与 `contextWait`/`validate`/`executor.resources` 毛刺（如实测命中）：在保持每帧真实 CEF 消息泵、真实输入与既有 `GPUGraph` 同步语义前提下消除同步等待与消息风暴，确保双后端零 VUID / Debug Layer 零报错、普通 `ExecuteGraph` 零计时污染。

## 3. Before/After Verification, Backlog Closure & Gates

- [ ] 3.1 [US1-2] 使用同一 `Tools/check_editor_frame_pacing.py` 在优化后复跑全部三组对照（Vulkan & D3D12），确认稳态引擎侧 `>= 100 ms` 长帧为 `0`、冷启动与 P95/P99/Max 明确改善，将完整前后对比与最慢帧时间线摘要写入 `evidence/verification.md`。
- [ ] 3.2 [US1-2] 前台执行双配置 `python build.py --config RelWithDebInfo` 与 `Debug`（验证绑定锁 0 变更、0 问题），运行全套回归门禁（`check_interface_encapsulation.py` 双配置、`check_gpu_timing.py`、`check_project_manager.py`、`check_standalone_player.py`、`check_external_project.py`、`test_command_bus_cli.py`、`GameInputTests`、`check_editor_launcher.py` 静默 + 后台 `--interactive` + 显式 `--interactive --input-mode foreground` 真实桌面门禁），将 `docs/backlog.md` 中 `[2026-12-17]` 长帧条目移入已解决记录。
