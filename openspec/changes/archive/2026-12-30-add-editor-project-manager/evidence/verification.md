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
