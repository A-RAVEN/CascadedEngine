# Tasks: unify-background-interactive-and-dynamic-cjk (`ED-11`)

## 1. Symmetric Background Input Channel for `CascadedPlayer` & Isolation Tests

- [ ] 1.1 [US1] 在 `Player/Main.cpp` 增加显式门控 `--no-activate` 与 `--background-input` 参数（遵守真值表：`--no-activate` 独立启用非激活窗口不改管道门控、`--enable-command-bus` 与 `development` 自动管道保持兼容、默认无参 `release` 零管道暴露）：在 `--background-input` 时对主窗口自动启用 `WindowInputEndpoint::SetSyntheticInputIsolated(true)` 并注册 `input.mouse_move`、`input.mouse_button`、`input.mouse_wheel`、`input.key`、`input.focus`、`window.state` 与引擎直读 `player.screenshot`（摆脱遮挡敏感的 `BitBlt` 抓屏）。
- [ ] 1.2 [US1] 升级 `Tools/check_standalone_player.py --interactive` 支持 `--input-mode {background,foreground}`（默认 `background`），后台模式全程断言 `GetForegroundWindow()` 绝不切至 `CascadedPlayer.exe` 并经 `player.screenshot` 验证移动/HUD/暂停/滑块像素变化，在 Vulkan 与 D3D12 双后端跑通；同步补充 `WindowSystem` 后台输入隔离回归用例验证 OS 干扰屏蔽与合成状态读数。

## 2. Dynamic On-Demand CJK Glyph Atlas in `IMGUIContext`

- [ ] 2.1 [US2] 在 `IMGUIContext/header/IMGUIContext/{IMGUIContext.h,ImGuiBinding.h}` 与 `IMGUIContext/IMGUIContext.cpp` 实现按需 UTF-8 非 ASCII 码点收集（经 `ImGuiBinding::RegisterUtf8Glyphs` 私有声明 + `.cpp` 实现规避不完整类型，覆盖全部文本控件含 `InputTextOnEnter` 返回后登记；ASCII 快速路径零分配、有界上限 2048 码点）、`ImGui::NewFrame()` 前安全重建 `ImFontAtlas`（保持 RGBA32 + identity swizzle）及在 `PrepareDrawData()` 视口循环前经当帧 `GPUGraph` `ScheduleData` + `Finalize(eSampled)` 同图纹理更新（旧 `m_Fontimage` 随 `shared_ptr` 在途保活释放）；清理手工 `kEditorUiExtraGlyphs` 逐字维护负担并暴露只读重建计数/图集尺寸诊断。
- [ ] 2.2 [US2] 在 `Test/GPUBackendTester/` 新增双后端（Vulkan & D3D12）`TestImGuiDynamicCjk` 像素读回回归（使用常用范围外生僻汉字 `饕餮鎏` 验证首帧登记 → 次帧自动重建上传 → `FindGlyphNoFallback` 命中且 GPU 像素非 `?`/非白块 → 稳态帧零重建）；同步更新 `Tools/check_project_manager.py` 字形校验与关闭 `docs/backlog.md` `[2026-11-30]` 条目。

## 3. Dual-Config Build, Encapsulation & Full Dual-Gate Verification

- [ ] 3.1 [US1-2] 前台执行双配置 `python build.py --config RelWithDebInfo` 与 `Debug`（验证绑定锁 0 变更、0 问题），运行双配置 `check_interface_encapsulation.py`、`GPUBackendTester` 双后端 `TestImGuiDynamicCjk` & `TestImGuiBinding`、`check_project_manager.py`、`test_command_bus_cli.py`、`check_standalone_player.py`（静默 + 双后端后台 `--interactive` + 显式 `--input-mode foreground`）、`check_external_project.py` 与 `check_editor_launcher.py`（静默 + 后台 `--interactive` + 显式 `--input-mode foreground`），整理证据后归档。
