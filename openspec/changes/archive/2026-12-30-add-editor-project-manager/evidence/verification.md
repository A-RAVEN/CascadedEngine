# PROJ-02 (`add-editor-project-manager`) 验收记录

- **日期**：2026-12-30
- **起点基线**：`04772231`（`PROJ-01` 已归档提交）
- **测试配置**：Windows x64，`RelWithDebInfo` & `Debug` 双配置普通构建（`CA_WITH_TRACY=OFF`、`CA_SHADER_LIFETIME_PROBES=OFF`），Vulkan & D3D12 双后端。

## 1. 红态基线记录

- `CascadedEditor.exe --project-manager --headless 2` → `Unknown argument: --project-manager`（`rc=2`）。
- `CascadedEditor.exe`（无参启动） → `Missing required argument: --project <dir>`（`rc=2`）。

## 2. 双门禁与单元测试验证结果

| 套件 | 配置 / 后端 | 结果 |
| --- | --- | --- |
| `python build.py --config RelWithDebInfo` & `Debug` | 双配置普通构建 | PASS（0 错误，`IImGui` 与全部 53 接口绑定指纹零变动） |
| `Test/GameInputTests`（含 `VerifyProjectManagerStoreAndHandoff`） | net8.0 | PASS（原子读写/大小写不敏感去重/降序排序/失效检测与清理/损坏 JSON 恢复/新建校验/移交环境变量白名单） |
| `python -O -B Tools/check_project_manager.py`（静默门禁） | RelWithDebInfo & Debug / Vulkan & D3D12 | PASS（CJK 178/178 覆盖、`--headless` 缺目标拒绝、冲突参数拒绝、双后端 `--project-manager --headless 10` 0 可见窗 0 CEF 0 残留） |
| `python -O -B Tools/check_project_manager.py --interactive --simulate-blocked` | 锁屏模拟 | PASS（退出码 `3` = `ENVIRONMENT_BLOCKED`） |
| `python -O -B Tools/check_project_manager.py --interactive --backends vulkan d3d12` | 真实解锁桌面 Vulkan & D3D12 | PASS（Vulkan 纯零参启动 / D3D12 `--backend d3d12` 启动 → 真前台 `SendInput` 填写外部 `%TEMP%` 3D 工程名/目录 → 点击「创建并打开」→ 管理器退码 `0` 退出且子编辑器主窗渲染 3 实体光照 3D 场景 `1440x877` → `WM_CLOSE` 退码 `0` 且 `recent_projects.json` 持久记录，0 残留） |
| 关键态截图目视核对（`tmp/pm-shots-{vulkan,d3d12}/{01_pm_recent,03_pm_filled,04_child_editor_3d}.png`） | Vulkan & D3D12 | PASS（单节点全视口工程管理器零 5 面板干扰、中文全清晰无 `?`、双后端像素一致、新建外部 3D 工程正常显示 `Ground`/`HeroCube`/`AccentBox` 与光照地面/立方体） |
| 全量回归：`CoreTests`（双配置）、`check_interface_encapsulation.py`（双配置 0 违规）、`check_assets.py`（3 示例 0 错）、`check_external_project.py`（双配置 10/10）、`check_editor_launcher.py`（双配置静默 + 双后端 `--interactive`）、`check_standalone_player.py`（静默 + 双后端 `--interactive`） | 双配置 / 双后端 | PASS（零回归） |

## 3. 双独立复审修订补录（Remediation Addendum）

针对双独立复审检出问题完成修订并全量复验：
- **[M1] CJK 覆盖扫描器与缺失字形**：`Tools/check_project_manager.py` 的 `verify_cjk_glyph_coverage()` 改用完整 C# 字符串词法扫描器（正确跳过 `//`、`/*...*/` 与 `'"'` 字符字面量，并强制断言每个源文件至少提取 10 个汉字），补齐此前漏检的 22 个汉字（`下个交共学拟方时显更机构标校状界着示色译非验`）至 `IMGUIContext/IMGUIContext.cpp` `kEditorUiExtraGlyphs`（现覆盖全部 **229** 个唯一汉字）。
- **[M2] 「保存并切换」防丢改动**：`ImGuiEditorShell.cs` 在 `Document.RequestSave(contentRoot)` 后严格校验 `!Document.Dirty && string.IsNullOrEmpty(Document.Error) && !Document.SaveAsOpen`，未完成保存或保存失败时绝不调用 `SwitchToProjectManager()` 并保留编辑器/报错提示。
- **[M3] 3D 模板 / Jolt 强制锁定 `Math3D`**：`ProjectManagerShell.cs` 在 `3d` 模板或勾选 `Jolt` 时禁用并锁定勾选 `Math3D（3D 数学与相机，必选）`。
- **[m1–m5] 健壮性加固**：`NativeDialogsAllowed` 纳入 `CASCADED_EDITOR_AGENT != "1"`；`ProjectManagerShell.Shutdown()` 取消并终止在途创建/构建子进程树防止孤儿进程；`ProjectManagerStore.LaunchEditorWithArgs` 用 `using var proc` 释放进程句柄；`ProjectManagerStore.Load` 将 `ResolveStorePath` 纳入 `try/catch`（已在 `GameInputTests` 补测非法路径安全回退）；文件夹选择器参数通过环境变量 `PM_PICK_TITLE`/`PM_PICK_INIT` 传入避免 PowerShell 引号插值。
- **复验结果**：`RelWithDebInfo` & `Debug` 双配置构建通过；`GameInputTests` PASS；`python -O Tools/check_project_manager.py` 双配置静默（229 唯一汉字覆盖）+ `--simulate-blocked`（`rc=3`）+ 双后端真实桌面 `--interactive` 全部 PASS，目视核对 `01_pm_recent`/`02_pm_create_tab`/`04_child_editor_3d`（Vulkan & D3D12）确认中文全清晰（含 `拟/时/界/显/示/状` 与锁定勾选的 `Math3D（3D 数学与相机，必选）`）。
