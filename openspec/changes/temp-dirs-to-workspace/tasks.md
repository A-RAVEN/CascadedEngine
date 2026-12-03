# tasks：临时目录迁工作区 tmp/

## 1. 地基与解析器

- [x] 1.1 `.gitignore` 加 `tmp/`（必须先于迁移落地，否则 UDF 锁文件污染 git status）。验收：`git check-ignore -v tmp` 命中且 exit 0（改前实测 exit 1，红绿对照成立）（evidence/1.1-*.txt）。
- [x] 1.2 C++ 解析器：CACore 新增 `CascadedTemp`（design D1：惰性解析+缓存；`GetModuleFileNameW` 向上找 `CMakeLists.txt`+`.git`；env `CASCADED_TMP_DIR` 优先；找不到抛 `std::runtime_error`，文案含「找不到仓库根，请设 CASCADED_TMP_DIR」）。验收：① 绿：tester 内打印解析结果 = `<仓库根>\tmp`（读数键 `tmp_root`）；② env 覆盖：设 `CASCADED_TMP_DIR=E:\xxx` 后读数=该值；③ 红：把整个 `out\build\x64-debug\bin` 复制到仓库外（如 `E:\outside-bin\`）跑 `--test TestIOErrorChannel --headless 5`，stderr 含「找不到仓库根」且 exit≠0，且 `%TEMP%` 快照无新增（evidence/1.2-*.txt）。
- [x] 1.3 C# 解析器：Scripting/Managed 新增 `CascadedTemp.cs`（起点 `Assembly.GetExecutingAssembly().Location`，空则 `ProcessPath`——**禁用 AppContext.BaseDirectory**，hostfxr 下为空串，design D1；其余同 1.2）。验收：①②同 1.2（读数键 `tmp_root_managed`）；③ 红：同一份仓库外 bin 跑 `--test TestEditorWindowPanel --headless 5`（C# 侧用例），stderr/读数含「找不到仓库根」且 exit≠0（evidence/1.3-*.txt）。

## 2. 迁移（design D2 清单，锚点逐字）

- [x] 2.1 C# 四处五调用换 `CascadedTemp.Root`（AssetBrowserProbe×2、WebViewPanelProbe、EditorService、ImGuiEditorShell 的 `ShellDataFolder()` 占位读数）。验收：`git grep -n -F "GetTempPath" -- Scripting/Managed` 命中 **0** 行（注释也算）；`TestEditorImGuiShell`/`TestImGuiAssetBrowser`/`TestImGuiWebViewPanel` 各 `--backend d3d12 --headless 10` exit 0，且读数 `asset_udf_path`/`webview_udf_path`/`shell_udf_path` 前缀 = 解析出的临时根（evidence/2.1-*.txt）。
- [x] 2.2 Main.cpp 21 处 `temp_directory_path()` 全换解析器（含 `E_ASSETBROWSER_FIXTURE_ROOT` 断言改「必须在解析出的临时根下」、两处 UDF 期望路径断言同步换根）。验收：`git grep -n -F "temp_directory_path" -- Test/GPUBackendTester` 命中 **0** 行；`git grep -n -F "%TEMP%" -- Test/GPUBackendTester/Main.cpp` 命中 **0** 行（注释与断言串一并清）；`TestIOErrorChannel`/`TestSourceImporters`/`TestImGuiAssetBrowser` 各 d3d12 exit 0（evidence/2.2-*.txt）。
- [x] 2.3 CoreTests 四文件换根（FileLoaderErrorTest 真实调用在 :65 一带）+ `Tools/check_csharp_host_failures.py` 的 `mkdtemp` 加 `dir=`。验收：`git grep -n -F "temp_directory_path" -- Test/CoreTests` 命中 0；CoreTests exit 0 且日志临时路径前缀 = 临时根；`python Tools\check_csharp_host_failures.py` exit 0（evidence/2.3-*.txt）。

## 3. 回归与规范

- [x] 3.1 总验收（能失败）：快照命令 = `Get-ChildItem $env:TEMP -Force | Where-Object Name -match '^(cascaded|Cascaded|io_error_channel)' | Select-Object -ExpandProperty Name`。跑前快照 → 依次跑：run-all 两后端、CoreTests、`--test TestSourceImporters`、`--test TestImGuiWebViewPanel`、`--test TestImGuiAssetBrowser`、`--test TestEditorImGuiShell`（各 d3d12，独立进程）→ 全部 exit 0 → 跑后快照，**差集 = 0**（期间若有其它会话写同名前缀目录，重跑本轮）。红态：临时把 Main.cpp 的 `io_error_channel_probe` 一处改回 `temp_directory_path()`，跑 `TestIOErrorChannel`，差集必须非空（验后改回）（evidence/3.1-*.txt）。
- [x] 3.2 tmp 残留：3.1 全量跑完后 `Get-ChildItem <仓库根>\tmp -Force -Recurse -Depth 1`：非 UDF 残留只允许两类且**逐个点名**——① 清理守卫的 remove_all 被占用句柄挡下的夹具目录（现状语义，proposal 明写不改清理守卫；迁根前 %TEMP% 基线 evidence/logs/apply-3.1-temp-before.txt 有同类残留对照）；② 设计上只在下一次运行开头才删的探针读数 txt。**这两类之外的任何新增残留类目 = 判红**；UDF 目录允许剩锁文件残留（现状口径，proposal 已载）但须逐个点名目录名与残留文件名（evidence/3.2-*.txt）。（判据修订见修订记录 3）
- [x] 3.3 文档同步：`CSharpHost/README.md` 四处 `%TEMP%` 默认值改临时根口径 + 配置表加 `CASCADED_TMP_DIR`（`python Tools\check_csharp_host_readme.py` exit 0）；`docs/testing.md` 引用 `%TEMP%` 的命令同步；**归档时手工同步** `openspec/specs/imgui-webview-panel/spec.md` Purpose 段（:7 的 `%TEMP%` 措辞，delta 机制改不到，写进归档交接）（evidence/3.3-*.txt）。
- [x] 3.4 最终构建：构建 exit 0 且日志含逐字 `BUILD SUCCESSFUL`；同源码复跑一次，`TestIOErrorChannel` 与 `TestEditorImGuiShell` 的 result.json 两次差集为空（evidence/3.4-*.txt）。

## 修订记录

1. 初版（2026-12-03）：依据用户明令「临时文件和临时log禁止写到C盘下，统一在工作文件夹下弄个临时文件夹」立项；迁移点清单来自全仓 grep 实测。
2. 对抗验证一轮修订（2026-12-03，四面 16 条全部处置，无驳回）：
   - 存在-001/一致-003（blocking）：spec delta 头名改为原文逐字「宿主必须离屏建 WebView2 并取回网页像素」，补齐 3 个 Scenario（改前只带 1 个，归档整块替换会丢 2 个）；Purpose 段 :7 改不到 → 3.3 点名归档手工同步。
   - 存在-002/影响-001（blocking）：删掉两处错挂——CEF `root_cache_path` 实为 `<bin>/cef/cache`（E 盘，移出范围）；`WebViewPanelHost.cs` 无 GetTempPath（UDF 默认真身在 EditorService.cs）。`ImGuiEditorShell.cs` 的 `ShellDataFolder()` 核实为占位读数（无真实写盘），处置=换根保读数键。
   - 存在-003/一致-001/影响-001（blocking）：清单补全——Main.cpp 实为 21 处 `temp_directory_path`（初版只列 5 处且行号指注释）；CoreTests 补 3 个 Bindings 测试文件；补 `check_csharp_host_failures.py` 的 mkdtemp、README 四处、testing.md。锚点全部改逐字引文。
   - 一致-002/影响-003（blocking）：C++ 解析器从 tester 内改放 CACore（CoreTests 独立目标只链 CACore）；C# 起点禁用 `AppContext.BaseDirectory`（hostfxr 下空串，会挡死正常编辑器），改 `Assembly.Location`→`ProcessPath`（既有先例 ResolveEditorWebRoot）。
   - 验收-002（blocking）：1.2/1.3 红态写死复制清单（整个 bin）、触发命令、错误通道与文案；解析器改惰性解析使两侧红态可分别观察。
   - 验收-003/存在-004（blocking）：grep 判据改 `git grep -n -F <符号> -- <路径>` 期望 0 行（原「仅剩一处」与 D1 禁回退矛盾，正确实现反而判红；C++ 真实符号是 `temp_directory_path` 不是 GetTempPath）。
   - 验收-004（blocking）：3.1 快照命令写死；补四条独立进程用例（run-all 顺序清单不含它们，原判据恒绿）；红态点名改哪一处。
   - 一致-004：3.2 残留判据改「非 UDF 残留=0、UDF 锁残留逐个点名」（原「无残留」与 UDF partial 清理现状冲突，必然红）。
   - 验收-001（misleading）：3.4 改「exit 0 + 逐字 BUILD SUCCESSFUL + 两用例 result.json 两次差集为空」。
   - 影响-002（misleading）：行号锚点全部改逐字引文；40 秒/5ms 出处核实成立（生效规范 :22）。
   - 影响-004（misleading）：`.gitignore` 加 `tmp/` 提为第一条任务（1.1），并写明改前 exit 1 的红绿对照。
3. apply 期判据修订（2026-12-03，主循环裁定，溯源=现状实测+%TEMP% 基线对照）：
   - 3.1 红态：原判据「跑后快照差集非空」对守卫清理成功的用例不可达（TempDirGuard remove_all 成功则差集恒 0）。处置一（已采用）：子 agent 用外部锁（lock.bin FileShare.None，不改测试逻辑）挡住收尾删除，字面判据实测达成（before=17/after=18/added=io_error_channel_probe）。处置二（补充口径，供后续复跑）：若不用外部锁，红态可改用「① 用例日志出现 %TEMP%\io_error_channel_probe\ 路径 且 ② 运行期轮询观测到目录出现」两项齐备。绿态判据不变（前后差集=0）。
   - 3.2 残留：原判据「非 UDF 残留 = 0」与现状冲突——清理守卫 remove_all 被占用句柄挡下（错误 ignored）的夹具目录、与设计上只在下一次运行开头才删的读数 txt，迁根前 %TEMP% 基线（evidence/logs/apply-3.1-temp-before.txt：4 目录+8 txt）即存在同类，proposal 明写不改清理守卫。改后：非 UDF 残留只允许这两类且逐个点名，**新增类目 = 判红**（不放松：新类目仍红、且必须点名）。
