# design：临时目录迁工作区 tmp/

## D1 临时根解析（唯一入口，两侧各一份，惰性解析+缓存）

- **C++：放 CACore**（`CACore` 新增 `CascadedTemp.h/.cpp`）。消费者两个：GPUBackendTester 与 CoreTests（CoreTests 是独立目标、只链 CACore——放 tester 内它拿不到，对抗验证一致-002）。解析：`GetModuleFileNameW(nullptr)` 所在目录逐级向上，找同时含 `CMakeLists.txt` 与 `.git` 的目录（bin→x64-debug→build→out→根，4 级，实测链成立）→ `<根>\tmp`。
- **C#：放 Scripting/Managed**（新文件 `CascadedTemp.cs`）。起点**禁用 `AppContext.BaseDirectory`**——hostfxr 宿主下实测为空串（EditorService.cs:308-309 有实测记录），会挡死正常编辑器启动（影响-003）。改用 `Assembly.GetExecutingAssembly().Location`，空则 `ProcessPath`——同文件 `ResolveEditorWebRoot`（EditorService.cs:2010-2034）的既有写法。向上找仓库根同上。
- 两侧共同三步：① 环境变量 `CASCADED_TMP_DIR` 已设 → 用它（绝对路径）；② 向上找仓库根 → `<根>\tmp`；③ 找不到 → 显式报错（C# 抛 `InvalidOperationException`、C++ 抛 `std::runtime_error`），文案统一含「找不到仓库根，请设 CASCADED_TMP_DIR」。**不做 %TEMP% 回退**（用户明令禁止写 C 盘；静默退回 = 静默降级）。
- **惰性解析**（首次调用才解析并缓存结果）：C++ 与 C# 的红态（仓库外运行）可分别观察，互不抢先触发。
- 子目录名沿用现有名字，只换根——清理守卫、UDF 锁语义、多面板目录互斥全部不变。

## D2 迁移点清单（grep 实测 2026-12-03；锚点=逐字引文，不用行号）

**C#（`git grep -n -F "GetTempPath" -- Scripting/Managed` 共 5 行 / 4 文件）：**

| 文件 | 逐字锚点 | 说明 |
|---|---|---|
| AssetBrowserProbe.cs | `Path.Combine(Path.GetTempPath(), DataFolderName)` 与 `…EmbeddedDataFolderName)` | 探针数据目录 ×2 |
| WebViewPanelProbe.cs | `Path.Combine(Path.GetTempPath(), DataFolderName)` | 探针数据目录 |
| EditorService.cs | `Path.Combine(Path.GetTempPath(),` | 渲染原型目录 + `cascaded-editor-webview2` 默认值真身 |
| ImGuiEditorShell.cs | `Path.Combine(Path.GetTempPath(), "cascaded-editor-imgui-shell")` | `ShellDataFolder()` 占位读数（快照链已退役，无真实写盘），换根保 `shell_udf_path` 读数键 |

**C++（`git grep -n -F "temp_directory_path" -- Test/GPUBackendTester/Main.cpp` 共 21 行）：** `io_error_channel_probe`；`CascadedAssetBrowser_`、`CascadedAssetProbe_`（:9722 一带）、`CascadedSourceImporters_`、`CascadedCodeSourceDisplay_`、`CascadedUnifiedContent_` 五个夹具根；`cascaded-editor-webview2-spike`（子进程 UDF env）；`cascaded_reverse_resource_probe.txt`、`cascaded_csharp_importer_probe.txt`；readings ×8（docking_frame×2、docking_layout、scene_spike、docking_sceneview、multiviewport、webview_spike、imguibrowser）；资产树夹具 `CascadedImGuiAssetBrowser` + 断言（`E_ASSETBROWSER_FIXTURE_ROOT`，改「必须在解析出的临时根下」）；UDF 期望路径断言 ×2（`cascaded-imgui-webview-spike`、`cascaded-imgui-asset-browser`，迁移后期望根同步换）。

**CoreTests（4 文件）：** `FileLoaderErrorTest.cpp`（真实调用 `temp_directory_path()` 在 :65 一带，:7 是注释）、`BindingsNativeShapesTest.cpp`、`BindingsNestedLayoutTest.cpp`、`BindingsRenderFoundationTest.cpp`。

**Python：** `Tools/check_csharp_host_failures.py` 的 `tempfile.mkdtemp` → `mkdtemp(dir=<临时根>)`。

**文档：** `CSharpHost/README.md` 四处 `%TEMP%` 默认值描述 + 配置表加 `CASCADED_TMP_DIR`；`docs/testing.md` 里引用 `%TEMP%` 路径的可执行命令。

## D3 spec 同步（机制已核）

生效规范 73 份里 `%TEMP%` 仅 `imgui-webview-panel/spec.md` 两处：`:22`（Requirement「宿主必须离屏建 WebView2 并取回网页像素」正文）与 `:7`（**Purpose 段**）。delta 用 MODIFIED 整条替换该 Requirement（**头名逐字 = 原文**，含全部 3 个 Scenario：网页像素到达/空白页负控/运行时缺失显式失败——MODIFIED 是整块替换，少带就丢）。`:7` 在 Purpose 段，delta 机制改不到 → tasks 3.2 点名归档时手工同步 Purpose 措辞。

## D4 风险

- **tmp/ 入库**：`.gitignore` 加 `tmp/` 是本 change 第一条任务（迁移前必须先落，否则 UDF 锁文件污染 git status）；「提交惯例排除」只是文字惯例，不够（影响-004）。
- **多进程并发**：同名子目录冲突与现状 %TEMP% 相同，不新增风险。
- **仓库外运行**：显式报错是既定行为（红态判据）；正常编辑器从 bin 启动走 D1 的 4 级链，不受影响。
- **tmp 残留判据口径**（tasks 修订记录 3 同步）：UDF 清理是 partial（锁文件占用，现状如此）——UDF 目录残留逐个点名；非 UDF 残留只允许两类既存语义（守卫 remove_all 被占用句柄挡下的夹具目录、下次运行开头才删的读数 txt，%TEMP% 基线有同类对照），**新增类目判红**。
