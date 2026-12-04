# temp-dirs-to-workspace：临时输出统一迁到工作区 tmp/

## 为什么

用户 2026-12-03 明令（原话）：「临时文件和临时log禁止写到C盘下，统一在工作文件夹下弄个临时文件夹」。规则已记入 `~/.dsh/AGENTS.md` §9，但项目代码里仍有多处把运行期临时产物写进 `%TEMP%`（C 盘）：编辑器/探针的 WebView2 用户数据目录、tester 与 CoreTests 的测试夹具与读数文件。实测还存在清理不净的残留（UDF 清理 `partial`：锁文件被占用删不掉）。

## 做什么

1. `.gitignore` 先加 `tmp/`（否则迁移后 UDF 锁文件污染 `git status`，`git add -A` 可把缓存入库）。
2. 引入统一的临时根解析（C++ 放 CACore——tester 与 CoreTests 两个真实消费者；C# 放 Scripting/Managed）：环境变量 `CASCADED_TMP_DIR` 优先；否则从模块/程序集位置向上找仓库根（标记：`CMakeLists.txt` + `.git`），取 `<仓库根>\tmp\`；找不到**显式报错**，不静默退回 `%TEMP%`（静默降级违反规则）。惰性解析（首次调用才解析并缓存），让 C++/C# 两条红态可分别观察。
3. 迁移下列写盘点（子目录名不变，只换根；清单来自全仓 grep 实测，逐字锚点见 design D2）：
   - C# 四处五个调用：`AssetBrowserProbe.cs`（两处 `Path.Combine(Path.GetTempPath(), …)`）、`WebViewPanelProbe.cs`、`EditorService.cs`（`cascaded-editor-webview2` 默认值真身在此）、`ImGuiEditorShell.cs`（`ShellDataFolder()` 占位读数，无真实写盘，换根保读数键）
   - `Test/GPUBackendTester/Main.cpp`：**21 处** `std::filesystem::temp_directory_path()`（io 夹具、四个 `Cascaded*_` 夹具根、`cascaded-editor-webview2-spike`、两个探针 txt、八个 readings txt、资产树夹具+断言+readings、两处 UDF 期望路径断言）
   - `Test/CoreTests` 四个文件：`FileLoaderErrorTest.cpp`、`BindingsNativeShapesTest.cpp`、`BindingsNestedLayoutTest.cpp`、`BindingsRenderFoundationTest.cpp`
   - `Tools/check_csharp_host_failures.py` 的 `mkdtemp`
4. 文档同步：`openspec/specs/imgui-webview-panel/spec.md`（唯一写死 `%TEMP%` 目录名的生效条款，MODIFIED 整条替换）、`CSharpHost/README.md`（四处 `%TEMP%` 默认值 + 配置表加 `CASCADED_TMP_DIR`）、`docs/testing.md` 相关命令。

## 不做什么

- **CEF 缓存不在范围**：`root_cache_path` 实为 `<bin>/cef/cache`（CefHost.cpp，E 盘），与 `%TEMP%` 无关（对抗验证存在-002/影响-001 纠正）。
- 不动 `test_output/`（已落工作目录）；不动 evidence 历史记录；不改各用例的清理守卫语义。

## 验收总纲

- `git grep -F "GetTempPath" -- Scripting/Managed`、`git grep -F "temp_directory_path" -- Test/` 迁移后均为 0 命中。
- 全量（run-all 两后端 + CoreTests + 四条独立进程用例）跑前跑后对 `%TEMP%` 做名称快照对比：新增=0；红态（临时改回一处）必须检出新增。
- 红态：整个 bin 复制到仓库外，C++/C# 解析器分别显式报错点名「找不到仓库根」。
