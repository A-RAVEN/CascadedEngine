# 测试规范

<a id="historical-acceptance"></a>
## 旧归档的验收更正

按原归档名反查。原件保留当时的任务勾选和失败记录，引用交付范围时请一并阅读补注。此处没有重新评分。2026-08-26 的双后端七项退出结果仅证明该次进程清理，不能替代逐项断言。

| 编号 | 原归档 | 当前可引用范围 | 证据与时间线 |
|---|---|---|---|
| [A10](design.html#history-a10) | [2026-08-23-fix-vulkan-api-correctness](../openspec/changes/archive/2026-08-23-fix-vulkan-api-correctness/tasks.md) | 三角形与窗口验证 · 撤回整体验收 | [补注](../openspec/changes/archive/2026-12-26-qualify-historical-acceptance-records/corrections.md#a10) |
| [A11](design.html#history-a11) | [2026-08-23-fix-vulkan-test-crash](../openspec/changes/archive/2026-08-23-fix-vulkan-test-crash/tasks.md) | 单项退出与整组退出 · 撤回整体验收 | [补注](../openspec/changes/archive/2026-12-26-qualify-historical-acceptance-records/corrections.md#a11) |
| [A12](design.html#history-a12) | [2026-11-01-vulkan-gpu-queries](../openspec/changes/archive/2026-11-01-vulkan-gpu-queries/tasks.md) | 计时、遮挡与管线统计 · 范围授权待核 | [补注](../openspec/changes/archive/2026-12-26-qualify-historical-acceptance-records/corrections.md#a12) |
| [A14](design.html#history-a14) | [2026-07-05-fix-cmd-buffer-alloc-failure](../openspec/changes/archive/2026-07-05-fix-cmd-buffer-alloc-failure/tasks.md) | 提前结束帧与分配成功 · 撤回分配成功结论 | [补注](../openspec/changes/archive/2026-12-26-qualify-historical-acceptance-records/corrections.md#a14) |
| [A15](design.html#history-a15) | [2026-09-20-engine-codegen-framework](../openspec/changes/archive/2026-09-20-engine-codegen-framework/tasks.md) | 生成头与真实编译 · 范围授权待核 | [补注](../openspec/changes/archive/2026-12-26-qualify-historical-acceptance-records/corrections.md#a15) |

本项目把测试分三层。**任何新功能都必须落在其中至少一层，并且留下一条"在缺陷存在时会变红"的断言** —— 只贴日志、只手工造一次红态、只写"已验证"，都不算测试。

## 三层，按"要不要进程 / 模块 / GPU"划分

| 层 | 载体 | 适合测什么 | 不适合测什么 |
|---|---|---|---|
| **① 纯逻辑** | `Test/CoreTests`（30 个 `.cpp`，`main` 在 `SerializerTest.cpp`） | 序列化字节、哈希值、反射与类型表、容器语义、绑定回调/嵌套镜像/公开值类型、原生五类表面的工厂与句柄往返、反向代理的结构（句柄 kind / releaseUser / 跳过方法 1013）、导入器退役/解耦（源码范围零命中 + 拉取式接口签名）这类**不碰模块、不开窗口、不需要 GPU**的判定 | 需要加载模块、需要真实后端、需要多进程或"启动即退出"的行为 |
| **② 进程内行为** | `Test/GPUBackendTester`（当前 **90** 个测试，用例名、顺序与套件归属见 `Test/GPUBackendTester/TestSuites.inc`；其中 `TestEditorAssetBrowser`、`TestWebRenderSpike`、`TestSourceImporters`、`TestCodeSourceDisplay`、`TestUnifiedContentModel` 与 `TestImGuiBinding`、`TestImGuiDockingFrame`、`TestImGuiDockingLayout`、`TestImGuiSceneViewSpike`、`TestImGuiDockingSceneView`、`TestImGuiMultiViewport`、`TestImGuiWebViewPanel`、`TestImGuiAssetBrowser`、`TestEditorImGuiShell`、`TestEditorAgentControl`、`TestCefWebPanel`、`TestPhysicsSandbox3D` 等独立探针必须**独立进程**跑，见下） | 要真后端、真要窗口、要在引擎内部断言某模块的行为（例：`IScriptHost` 可用、`Tick` 回值正确、10 类窗口回调与生命周期、C# 提交三角形的真实像素、C# 按着色器参数驱动的常量色像素、C# 纹理采样的真实像素、C# 场景的序列化往返 / 生命周期 / 场景→图像素、C# 工厂/资源经反向代理被 C++ 调到、C# 导入器拉取式产资源 + 着色器导入器字节对拍、批式读写六条 I/O 失败路径、编辑器资产浏览的 list-assets 条目与 assets-changed、统一内容根的游戏程序集加载 / 内容根树 / 脚本资源注册、ImGui 窗内嵌 WebView2 的像素桥与 CDP 输入、编辑器 ImGui 壳的 C++ 帧宿主 / 场景外部纹理 / 资产面板 / 捕获节奏、CEF 实时面板的帧前进 / CDP oracle / 原生输入 / 回调内 p95、GPU 内存统计与临时资源分配/同步/退休回归、双后端 3D 体纹理与子资源/swizzle 视图回归、项目侧 3D 物理沙盒双后端编辑器与试玩回归） | 进程级失败（启动就该非零退出）、需要改环境变量的场景 |
| **③ 进程级 / 多进程** | `check_*.py` 前缀共 15 个（`Tools/` 9 个 + `Tools/CodeGen/` 6 个），外加 `verify_readme.py`、`read_dump.py`、`spin_check.py` 三个助手 | "缺文件 / 版本不符 / ABI 不符 ⇒ 退出码与错误串"这类**一启动就失败**的路径；生成物与审计表的对账；两侧日志逐字段对拍；正常/负向像素报告的对账；`CSharpHost/README.md` 的 ABI 读数对拍；独立编辑器启动器 `CascadedEditor.exe` 在 2D/3D 双后端的无头启动与负向参数验收 | 需要引擎内部状态的断言 |

## Python 验收脚本的优化模式回归

检查器里的必要调用和判据使用显式分支、异常或 unittest。脚本字符串中的子进程也要保留这些检查。复验时先使用与生成绑定一致的构建目录。在仓库根目录的 PowerShell 中运行以下命令，第二条检查命令使用第一条打印的新目录。

```powershell
$build = (Resolve-Path out/build/x64-relWithDebugInfo).Path
$previous = $env:CascadedBindingDir
try {
    $env:CascadedBindingDir = Join-Path $build 'codegen/bindings'
    $lines = python Tools/check_scene_components.py | Tee-Object -FilePath "$build/scene-component-check.log"
    if ($LASTEXITCODE -ne 0) { throw '组件生成回归失败' }
    python Tools/test_acceptance_optimization.py --tool "$build/bin/CodeGen.exe" --components $lines[0]
    if ($LASTEXITCODE -ne 0) { throw '优化模式验收失败' }
} finally {
    $env:CascadedBindingDir = $previous
}
```

矩阵分别启动普通解释器、-O、-OO 和两种 PYTHONOPTIMIZE 环境，记录实际优化级别。负例只在非零退出且命中对应诊断时成立。它检查验收函数及内联子进程的失败传播，编辑器、真实发布和其他脚本仍按各自命令运行。此处的环境变量只需在这次测试的终端使用。

## Windows 无人值守回归

从仓库根目录运行，使用 Debug 产物。以下两个入口均在 Vulkan、D3D12 上真实提交 GPU 工作，默认帧数为 10。

| 命令 | 运行内容 |
| --- | --- |
| `python Tools/run_gpu_regression.py` | 默认 quiet。离屏绘制、GPU 读回、C# 资源及场景网格重开。每例使用独立进程，进程树出现可见窗口或取得前台焦点即失败。 |
| `python Tools/run_gpu_regression.py --suite desktop` | 显式桌面集成。测试会显示窗口，验证交换链呈现、脚本建窗与回调、编辑器面板及 resize。 |
| `GPUBackendTester.exe --list --suite quiet` | 列举静默用例；用 `desktop` 查看桌面用例，省略套件可列出含独立探针的全部用例。 |
| `GPUBackendTester.exe --suite quiet --test TestReferencedSceneMeshes --headless 10` | 单跑离屏网格验收。旧的按名交互或手动展示命令继续可用。 |

Python 入口为每个后端共用 240 秒与 64 MiB 日志预算，支持 `--timeout` 和 `--log-bytes`。启动时打印本轮目录。每后端的 `summary.txt` 记录套件和结果，`results.json` 汇总本轮已取得的记录，通过时包含全部预期用例；各次执行的报告和 `test_output/` 位于用例或桌面子目录。选例不齐、重复、像素错误、弹窗、超时、超量日志或进程失败均返回非零。用 `python Tools/check_gpu_regression.py` 验证报告判定、窗口观测、进程树清理与日志预算。

`TestReverseVoidCallback` 是使用真实托管实现的独立用例。运行 `out/build/x64-debug/bin/GPUBackendTester.exe --backend vulkan --headless 4 --test TestReverseVoidCallback`，D3D12 同理。它在第一次 OnFrame 调用内核对 1012、方法名与原消息，再验证同实例和另一实例均可继续调用。

2026-12-06 的完整实跑涵盖两后端各 22 条常规用例、独立回调、受控超时和输出超限。[验收记录](../openspec/changes/archive/2026-12-06-harden-regression-diagnostics/evidence/results.md)

### 场景引用导入网格

独立运行 `GPUBackendTester.exe --test TestReferencedSceneMeshes --backend vulkan --headless 10`；D3D12 使用 `--backend d3d12`。测试用真实导入的双三角形网格检查两实例、五个像素、v1/v2 存盘、重开和坏引用。设置 `CASCADED_MESH_FIRST_FACE_ONLY=1` 可复现第二个面缺失时的像素断言失败。

### 场景相机与不透明绘制

日常运行 `python Tools/run_gpu_regression.py`。单跑相机用例可执行 `GPUBackendTester.exe --suite quiet --test TestReferencedSceneMeshes --headless 10 --backend vulkan`，D3D12 使用 `--backend d3d12`。用例从同一份 CAMH 生成多个实例，检查 v3 镜头、跨 shader 的深度遮挡、反向提交、近远裁剪、相机切换及几何上传次数。离屏宿主依次提供方形、零尺寸和宽屏目标。各视角的原始读回写入工作目录的 `test_output/scene-*.png`。

窗口与编辑器验收单独运行 `--test TestCSharpScene`、`--test TestEditorAgentControl` 和 `--test TestEditorImGuiShell`，使用同样的后端和 `--headless 10` 参数。编辑器在 SceneView 内用右键拖动绕转、中键平移、滚轮缩放。`TestEditorAgentControl` 打开与游戏相同的 v3 资源，保存导航前后的场景纹理，核对游戏像素、实体选择、脏标记和保存字节。

## 原生任务调度回归

从仓库根目录运行 `python Tools/check_task_scheduler.py`。入口使用 Debug 产物 `TaskSchedulerTests.exe`，每个用例在独立子进程内加载计时和调度模块，无需 GPU 或窗口。可用 `python Tools/check_task_scheduler.py dedicated batches` 单跑，默认每例限时 12 秒；超时或断言失败时打印用例名、退出状态及最后的阶段读数。

检查项包括空闲专用 worker 的唤醒、外部线程创建或接手调度器时的主线程归属、帧事件与前置任务、两批重叠提交、显式与隐式提交、重复等待及嵌套 `ParallelFor`。两批用例让第二批先完成，核对第一批完成后等待才返回以及两个执行计数都为一。常规 GPU 回归另覆盖文件 I/O 批处理的隐式等待和 C# 渲染宿主提供调度器的路径。

## 同步文件批与顺序写入

从仓库根目录用 `build.bat SyncIOTests --offline-fetch --with-tracy` 构建独立宿主。该目标不在默认构建中。先运行 `out/build/x64-relWithDebugInfo/bin/SyncIOTests.exe standalone`，再开两个独立进程，分别配置 `CASCADED_WORKERS=0` 和 `CASCADED_WORKERS=4`，运行同一程序的 `verify`。三次均须退出 0，核对实际 DLL 路径、顺序写、生成资源、重试与并发结果。verify 还需核对工作线程数和外层任务。

顺序模型在稳定的源缓冲上逐字节解释三种写模式，用独立文件流读回整份结果。把后续旧区间拼回新请求之后，会在首个桥接案例偏移 2 读回旧 B。只合并一个后继会在跨多段案例失败。若先压平覆盖序列再判断同值，时间哨兵会发现错误免写。双端 `TestGeneratedAssetCodecs` 另查增量回写与托管资源保存。

## 跨模块性能插桩（原生与第三层）

RelWithDebInfo 构建后在仓库根运行。ProfilerTests 验证宏裁剪、停用路径零分配与零后端访问、并发注册、容量、重入、异步活动、旧令牌和两个 DLL 统一及分裂实例。故意传入未知和冲突名字会打印诊断。ProfilerRestart 要求四个写入线程跨 100 次切换后每个后端的首尾计数相等。任一检查失败返回非零。

```powershell
out/build/x64-relWithDebugInfo/bin/ProfilerTests.exe
out/build/x64-relWithDebugInfo/bin/ProfilerRestart.exe
python Tools/check_profiler_cost.py --capture tmp/profiler.json --pairs 12 --summary tmp/profiler-cost.json
python Tools/check_profiler_cost.py --replay openspec/changes/archive/2026-12-16-add-modular-profiler-runtime/evidence/samples.json
```

基准比较裁剪、停用与计数后端，区分直接双层作用域和四线程短任务。核验事件配对、任务校验和与二进制身份。P1 采集与离线复算均输出 PASS 72 processes, 12 pairs。运行耗时受机器负载影响。

## Tracy 客户端与双后端采集（第二、三层）

在仓库根运行。先将 Tracy 0.12.2 的 Windows 发行包解压到 `tmp/tracy/bin`，来源与用法见 [Tracy 接入说明](../Profiler_Tracy/README.md)。脚本校验采集与导出工具摘要。只复算仓库证据时可以直接运行最后一条。

```powershell
.\build.bat --config RelWithDebInfo --render-fixtures
$bin = 'out/build/x64-relWithDebugInfo/bin'
& "$bin/ThreadManagerProfilerTests.exe"
& "$bin/ProfilerGraphProbe.exe"
Copy-Item "$bin/ProfilerTrace.exe" tmp/tracy/plain.exe
.\build.bat --config RelWithDebInfo --with-tracy --render-fixtures
python Tools/check_frame_submission.py
python Tools/check_tracy.py
python Tools/check_tracy.py --replay openspec/changes/archive/2026-12-16-integrate-tracy-profiler/evidence/samples.json.gz --output tmp/tracy/replayed
```

线程测试覆盖休眠、任务异常传播、动态名称上限、唤醒及退出。阶段测试覆盖原有探针、注释、通用插桩三者的八种组合和中途停采。采集脚本默认交替测六轮，可用 `--pairs` 选择 3 到 20 轮，`--tools` 和 `--plain` 分别指定工具和未编入客户端的测试程序。缺少预期区间、连接状态错误、像素或提交数变化时返回非零。实测输出 `PASS CPU trace, disconnect, 2 offscreen backends and 6 cost pairs`。原始文件以 SHA-256 命名，保存在 `tmp/tracy/results`，可能含本地路径，不入库。CSV 以外的线程名与帧标记还可用归档 evidence/check_names.py 读取本次同版轨迹的首块，参数为结果目录，需要 zstandard 0.23.0。

## C# 与原生性能区间

在仓库根运行。编译对照使用支持 C# 13 的 SDK，检查 `ProfilerScope` 在挂起前结束可编译，跨过 await 再 Dispose 必须报告 CS4007。宿主测试使用 Vulkan 和同一份 ProfilerGame 脚本夹具。

```powershell
python -B Tools/CodeGen/test_scalar_returns.py
.\build.bat --config RelWithDebInfo --render-fixtures --check-profiler-await
python -B Tools/check_managed_profiler.py --no-tracy --output tmp/profiler-plain
.\build.bat --config RelWithDebInfo --render-fixtures --with-tracy
python -B Tools/check_managed_profiler.py --tools tmp/tracy/bin
python -B Tools/check_managed_profiler.py --replay openspec/changes/archive/2026-12-16-generate-managed-profiler-bindings/evidence/tracy.json.gz --output tmp/profiler-replay
```

普通构建覆盖采集关闭、无服务、测试记录后端、回调中途停采四组，Tracy 构建增加真实连接。每次额外启动一个错版宿主，要求 Boot 报布局错误并在业务代码前退出。核对程序集摘要、渲染像素与资源字节数、异常错误码、同线程栈、跨线程令牌、版本回收和新旧来源。记录后端按事件写日志，耗时含 I/O。初次注册单列。预热组执行 1024 次作用域和计数器更新，分别核对操作数及读取错误码次数。额外分配对照必须检测到至少 256 字节，正常组每线程托管增量分配必须为零。原始轨迹和进程日志只保留在本机。

归档 evidence 中的 pairs.py 和 editor.py 在仓库根目录运行可复算历史耗时与重载事件。历史限时录制只作对照。

## Tracy 自然退出

带 Tracy 构建后，在仓库根目录运行 `python -B Tools/check_tracy_shutdown.py --editor`。依次检查旧文件、丢失文件、较新文件，随后在 Vulkan 编辑器里更新临时脚本并重载。省略 `--editor` 只做前三组。采集器无需录制时限。测试进程看门狗超时算失败。

独立用例要求 17,408 次工作区间及第 42 行的 Trace.Source。编辑器验证 15 次模块初始化、13 次启动、6 次命令以及最终只存活一个上下文。每组要求宿主和采集器均返回 0，导出可读。若恢复无符号线程却仍把源码请求放入符号队列的行为，缺失和较新文件两组会超时。结果在 tmp/tracy/shutdown-* 下。

## 旧计时器开销与事件保留（第三层）

P2 已移除旧计时器和 TimerAudit.exe。原始采集命令只适用于 P0 提交 0c6f1c9。当前仓库可用 Python 3.10 以上版本离线复算，数据和判据见[离线审计报告](../openspec/changes/archive/2026-12-16-audit-legacy-timer-overhead/evidence/audit.html)。新测量使用上一节的 ProfilerBench。

```powershell
python Tools/check_timer_overhead.py --replay openspec/changes/archive/2026-12-16-audit-legacy-timer-overhead/evidence/samples.jsonl --self-test
```

`--replay` 校验原始记录并输出统计，`--summary` 可将统计写到指定文件。`--self-test` 追加只写不清空、容量保留、接收线程缺失和工作量扰动等对照。归档样本实测输出 `PASS 51 processes, 6 pairs`。核验通过返回 0，超时、中断、工作量不匹配、事件状态错误或样本损坏返回 1，命令参数解析失败返回 2。复现旧计时器积累属于有效测量。

## 统一约定

1. **命名**：①层 `<主题>Test.cpp` 里一个函数一个用例；②层 `Test<主题>`（会成为 `--list` 里的一行）；③层 `check_<主题>.py`。
2. **必须能失败**：每条测试都要在文档或注释里写清"**怎么把它弄红**"。写不出红态构造方法 = 这条测试不算数。
3. **红态构造优先用运行时开关，不改源码**：需要模拟"版本不符 / 抛异常"这类异常路径时，用环境变量开关（例：`CASCADED_CSHARP_SELFTEST=abi-mismatch`）而不是临时改 `.cpp`/`.cs` 再改回来 —— 后者既脏工作区，又不可重复。
4. **进程级测试必须自己还原**：③层脚本只改工作区 `tmp\` 里的副本与输出目录；跑完必须让工作区与产物回到跑之前的状态（脚本里写在 `finally` 段）。
5. **判定与读数**：①层打印 `PASSED` 行、退出码 0/1；②层每个测试在 `test_output/result.json` 里有一行 `{"name","status","duration_ms","exit_code"}`，**进程退出码 0 = 所有被选中的测试都 pass、1 = 至少一条 fail**（`vulkan-gpu-queries` 任务 1.2 起，此前 `main` 无条件返回 `EXIT_SUCCESS`），判定仍以 `status` 为准；③层退出码 `0` 全过 / `1` 有失败 / `2` 判据自身失效（找不到被测程序或产物）。
6. **失败信息要能直接定位**：`期望什么 / 实际什么 / 怎么重跑这一条`。禁止只写"失败"。
7. **产物不入库**：`test_output/`、`crash_*.dmp`、工作区 `tmp\` 下的中间文件都是跑测试的产物，跑完清掉。

## 现有测试清单

### ① `Test/CoreTests`（30 个 `.cpp` 和 CMakeLists.txt）

`ArrayRefTest` / `BindingsCallbackTest` / `BindingsCrossInterfaceTest` / `BindingsGetApiTest` / `BindingsHandleTest` / `BindingsLayoutTest` / `BindingsNativeShapesTest` / `BindingsNativeSurfaceTest` / `BindingsNestedLayoutTest` / `BindingsRenderFoundationTest` / `BindingsReverseTest` / `BindingsWeakHandleTest` / `CodeGenKindsTest` / `CodeGenMetaTest` / `CodeGenRuntimeTest` / `EmitReflectionTest` / `FileLoaderErrorTest` / `FriendLikeTest` / `GeneratedContainerTest` / `GeneratedHashContainerTest` / `GeneratedHashTest` / `GeneratedSerializerTest` / `GPUMemoryLedgerTest` / `ModuleLifecycleTest` / `PipelineStateObjectTest` / `ResourceBatchTest` / `ResourceImporterTest` / `SerializerTest`（含 `main` 与分配烟测）/ `ShaderLibraryBytesTest` / `WindowBindingsCompileTest`。

跑法：`out\build\x64-debug\bin\CoreTests.exe`（退出码 0，`PASSED` 行数当前为 **27**，原 26 行全部保留，新增 `Module lifecycle test PASSED`）。

模块生命周期测试通过公开工厂接口记录逐对象构造、登记、链接和逆序销毁。若按全部工厂调用释放或等到登记返回才接管对象，登记后异常会出现多余释放或遗漏。独立的 `ModuleLifecycleTests.exe` 与 `IOManager_FS.dll` 放在同一构建的 bin 目录。分别用 `registered`、`interrupted`、`linked` 启动三个进程，均应退出 0，末行 `loadedAfter=0`。只有完整链接会创建并释放见证对象，且要记录 `loadedAtRelease=1`。

`ResourceImporterTest` 由 `resource-importer-refactor` 加入：按目录递归扫 **C++ 源码范围**（`GeneralResources/header+private`、两个后端的 `ShaderLibrary` 目录）断言旧 1:1 导入器抽象 / 模板（折行感知）/ 后缀扫描成员 / 旧入口名零命中，断言两个着色器导入器的源码里没有五个写注册表入口，并用编译期成员指针 + `SingleResourceProductions` 的最小行为对拉取式接口的签名与"先问 HasNext 再取一条、取完即空"钉死。**怎么把它弄红**：把任意一个退役符号写回范围内源码 ⇒ `E_IMPORTER_RETIRED` / `E_IMPORTER_TEMPLATE`；在 `ShaderImporter_Vulkan.cpp` 里加一句 `RegisterResource` ⇒ `E_IMPORTER_REGISTERS`；把 `SingleResourceProductions::NextResource` 改成不清空指针 ⇒ `E_IMPORTER_ITER_SECOND`。`BindingsReverseTest` 由 `csharp-reverse-interface-binding` 加入：直接 include 反向夹具产物，用 C 函数指针当"假 C# 实现"，断言代理继承/可实例化、句柄表 kind 1→4（强 → 借用）、每条被绑定虚方法真的调到、`CA_BIND_SKIP` 的方法抛 1013、`releaseUser` 只调一次、保活计数 1→0、旧句柄 1001 且重复释放幂等。**怎么把它弄红**：把生成的代理方法体改成空体 ⇒ `impl.*Calls` 不涨；删掉代理析构里的 `release(m_user)` ⇒ `releaseUser 没有被调`；删掉 `TakeOwnership` 里的 `entry.kind = 4` ⇒ kind 断言红。
`FileLoaderErrorTest` 由 `failure-visibility-hygiene` 加入：统一临时根（工作区 `tmp\`）下的真文件验证 `cacore::file_error` 的三条红态判据（缺失路径读文本 / 读二进制、父目录不存在的写）与两条对照（0 字节文件、正常写读）；`LoadBinaryFile` 的读不足分支与 `WriteBinaryFile` 的写流失败分支没有独立注入读数（只实现检查 + 走读），见 `CACore/README.md` 的错误行为表。`BindingsNativeSurfaceTest` 直接 include 真实接口的生成产物，断言五个原生表面的工厂槽 / 句柄往返 / 窗口尺寸与后台缓冲描述，并含一条值类**第二条对象通道**的读数：`Present` 用 `WindowHandle` 构造的后台缓冲引用必须回错误码 0 且呈现清单收到 1 项（`[原生表面] Present(windows 句柄构造) 错误码=0 呈现项=1`）。旧的 `ScriptRenderBridgeTest` 随桥一起删除（5.1），它原来的拒绝路径 / 字节复制 / 图结构判据由四条 C# 渲染用例与托管读数行承接。

### ② `Test/GPUBackendTester`

#### 原生图录制与执行

以下三项独立运行，使用仓库根目录和 Debug 测试器。每项成功返回 0，断言失败返回非零。连续运行时请保留各自的报告，避免启动下一项时清理日志。

```powershell
$tester = ".\out\build\x64-debug\bin\GPUBackendTester.exe"
foreach ($gpu in "vulkan","d3d12") {
    foreach ($case in "TestGraphRecording","TestGraphKernels","TestGraphTransfers") {
        & $tester --backend $gpu --test $case --headless 1 --report "tmp/$gpu-$case.json"
        if ($LASTEXITCODE -ne 0) { throw "$gpu $case failed" }
    }
}
```

| 用例 | 判定方法 |
| --- | --- |
| TestGraphRecording | 在执行前直接检查 2×3×5 的分派、两个内核名称与参数引用、阶段顺序及第二段上传的字节偏移。 |
| TestGraphKernels | 使用仅该测试挂载的 Slang 双入口模块。每个入口写入独立顶点缓冲，两个参数块的水平偏移不同。读回两张 64×64 纹理，在预期一侧得到红色，另一侧得到蓝色。 |
| TestExternalTextureTransfer | 使用同适配器 D3D11 共享纹理检查实际源和目标像素、借用有效期、图内顺序与跨图依赖。Debug 另验证独立队列、前序读者和部分提交。 |
| TestGraphTransfers | 同一张图中两次上传到相同纹理及顶点缓冲，每次紧接一次采样绘制。顶点 UV 决定红通道，采样的透明度决定蓝通道，两张图的中心像素依次为蓝色和红色。 |

#### 空图与其他回归

窗口呈现前读回用 `python -B Tools/check_backbuffer_readback.py out/readback-run` 单独检查。使用新的输出目录，预先构建 Debug 和 RelWithDebInfo 的 tester 与后端。每个进程只对一个隐藏的真实窗口申请一次捕获，同时绘制离屏纹理。成功时看登记、记录复制、捕获完成和中心红色，拒绝时看模拟来源、拒绝原因、未改写的目标及零复制。两者都须呈现成功并读取蓝色离屏像素。每个后端和构建另有一组故意填错期望，只有指定的 token 错配错误才算检出。该组进程的退出码为 1。模拟不能证明机器天然不支持读回。

`TestEmptyGPUGraph` 独立运行。父进程限制时长，避免空图挂起拖住全量回归。从仓库根目录分别执行下面两条命令。每个进程启动时会清理测试日志，排查时先保存上一轮的 `test_output/TestEmptyGPUGraph.log`。

```powershell
python -c "import subprocess; subprocess.run(['out/build/x64-debug/bin/GPUBackendTester.exe','--backend','vulkan','--test','TestEmptyGPUGraph','--headless','1'],timeout=60,check=True)"
python -c "import subprocess; subprocess.run(['out/build/x64-debug/bin/GPUBackendTester.exe','--backend','d3d12','--test','TestEmptyGPUGraph','--headless','1'],timeout=60,check=True)"
```

用例从原生入口提交空图，再读回同一后端绘制的红色三角形。纯上传图需逐字节匹配已知纹理，纯呈现图需完成之前登记的后台缓冲捕获。呈现检查使用隐藏且不抢焦点的真实窗口，要求表面支持后台缓冲回读。保留可见窗口拦截，核对原生呈现结果与捕获完成。此检查不证明桌面显示效果。

在启用 `CA_SHADER_LIFETIME_PROBES` 的本机构建上，从仓库根目录运行 `python Tools/check_vulkan_recording.py out/vk-recording`，目录须为新路径。用同一命令加 `--offline` 可以复算已有证据。同步与延迟分别在首个和第二个帧缓冲实际创建时注入错误，检查未提交图没有发布状态，恢复后两个目标均有绘制和清屏结果。部分提交另用隔离进程核对已提交前缀的完成点、资源保活与失败隔离。只有探针构建包含注入入口。

Debug 构建中的同一测试还交替排列两个窗口，核对 12 张图的 24 次成功呈现。Vulkan 在首次取图注入过期结果，核对零提交、零呈现和空完成点，随后重建交换链继续呈现。以上检查随常规测试运行。

2026-12-05 的 Vulkan / D3D12 独立用例分别为 98 ms / 42 ms，两者均通过。[验收记录](../openspec/changes/archive/2026-12-06-fix-empty-gpu-graph/evidence/results.md)

提交结果回归沿用 `TestEmptyGPUGraph`。空图与无效着色器图都应零提交，分别返回 Empty 和 Rejected。绘制、纯传输与仅 finalize 各检查实际提交次数，最后一项另外核对呈现尝试数与成功数。Vulkan 提交返回时应完成本图。把拒绝结果改成 Empty、漏记提交或将呈现计入提交次数，结果断言都会失败。

`TestGraphSubmissionFixture` 驱动两条模拟队列，经由后端共用的提交记录接口检查暂停、放行、同队列再次提交、第 2 次提交被拒绝、信号失败、等待失败、超时与设备丢失。超时使用固定观察次数，外层再限制整个测试进程的时长。去掉后续提交对旧完成位的清除，或让信号失败仍登记有效信号，夹具断言会失败。资源保留由提交及完成位模拟，实际帧上下文与设备资源由后端回归覆盖。

```powershell
python -c "import subprocess; subprocess.run(['out/build/x64-debug/bin/GPUBackendTester.exe','--backend','vulkan','--test','TestGraphSubmissionFixture','--headless','1'],timeout=60,check=True)"
```

`TestSimpleTriangle` / `TestTriangleWithConstantColor` / `TestTriangleWithStructuredBufferColor` / `TestTriangleWithImageBuffer` / `TestDoublePass` / `TestComputeBuffer` / `TestReadback` / `TestShaderLibraryMounts` / `TestShaderObjects` / `TestShaderVersions` / `TestMultiBackendParameters` / `TestCachedShaderLibraries` / `TestNestedShaderBindings` / `TestShaderImageDependency` / `TestIMGUI` / `TestScriptHost` / `TestWindowLifecycle` / `TestWindowSharedHost` / `TestCSharpWindow` / `TestCSharpTriangle` / `TestGPUTiming` / `TestCSharpConstantColor` / `TestCSharpStructuredBuffer` / `TestCSharpTextureSampling` / `TestEditorWindowPanel` / `TestIOErrorChannel` / `TestCSharpScene` / `TestCSharpResourceFactory` / `TestReverseRoutes` / `TestCSharpImporter` / `TestCSharpAssets` / `TestCSharpWindowCallbacks` / `TestReverseVoidCallback` / `TestEmptyGPUGraph` / `TestBackbufferReadback` / `TestGraphSubmissionFixture` / `TestGraphRecording` / `TestGraphKernels` / `TestGraphTransfers` / `TestImageUploadFailure` / `TestDeferredGraphTransfers` / `TestDeferredGraphQueues` / `TestOrdinaryGraphRetirement` / `TestExternalTextureTransfer` / `TestGPUMemoryStatistics` / `TestVulkanPlacement` / `TestGPUMemoryUploads` / `TestPersistentBuffers` / `TestTransientScaling` / `TestTransientHistory` / `TestTransientLifetimes` / `TestTransientRetention` / `TestGraphCacheRetirement` / `TestCacheFramebuffer` / `TestGraphAllocation` / `TestGraphVolumeViews` / `TestTextureSubresourceViews` / `TestGraphBlocks` / `TestGraphConstants` / `TestGraphBuffers` / `TestVulkanStaging` / `TestGeneratedGraph` / `TestGraphBindings` / `TestImGuiBinding` / `TestImGuiDockingFrame` / `TestImGuiDockingLayout` / `TestImGuiSceneViewSpike` / `TestImGuiDockingSceneView` / `TestImGuiMultiViewport` / `TestImGuiWebViewPanel` / `TestImGuiAssetBrowser` / `TestEditorImGuiShell` / `TestEditorAgentControl` / `TestCefWebPanel` / `TestDockDropRetarget` / `TestViewportGraphLifecycle` / `TestProjectRenderPipelines` / `TestViewportGraphs` / `TestReferencedSceneMeshes` / `TestGeneratedAssetCodecs` / `TestScopedScriptTasks` / `TestEditorAssetBrowser` / `TestWebRenderSpike` / `TestSourceImporters` / `TestCodeSourceDisplay` / `TestUnifiedContentModel` / `TestAsyncReadback` / `TestImGuiTeardown` / `TestLegacyShLibCompat`。

`TestCSharpImporter` 由 `resource-importer-refactor` 加入（**第 21 条，`--list` 里最后一行，全量里必须排在 `TestCSharpWindowCallbacks` 之前**，因为它依赖 C# 运行时；同时它会在 Vulkan 上重导入一次着色器库，之后只剩那条关运行时的用例）。两段判据：① **导入器级字节对拍** —— 启动时那一次 `ScanSourceDirectory` 已把 `<后端>ShaderLibrary.shLib` 写到资源根，测试算它的 SHA-256 并与**改动前**（2026-11-22 20:02 的 tester 运行，存档 `openspec/changes/resource-importer-refactor/evidence/2.2-改前字节.txt`）逐字节比：Vulkan `7a3d7d0c…7c81`、D3D12 `5d9551ca…93f3`；② **C# 导入器端到端** —— `Scripting/Managed/ResourceImporterProbe.cs` 按 `CASCADED_CSHARP_IMPORTER_PHASE` 阶段机真跑"造 C# 导入器 / 第一次扫描 / 第二次扫描（源目录不存在）/ 报序列化计数"，把句柄、保活计数、Produce 次数写进 `CASCADED_CSHARP_IMPORTER_READINGS`；C++ 侧经 宿主隔离驱动的 `EngineApi::get_interface_api` 两段调用（11/12） 取 **CSharpHost 的**两张反向函数表，`ResolveImpl` 后 `AddImporter`，再跑两次 `ScanSourceDirectory` 并断言：同一导入器实例一次 `Produce()` 产两条（两条路径 `HasResource` 真、`GetResource` 是同一实例、不是同一个对象）、写字节钉死 `{C5,01}` / `{C5,02}` 且落盘字节相同、`CreateProxy` 之后保活 1、第二次扫描（传入不存在的源目录）**不早退**且重导入**换掉旧对象**（两个旧借用句柄都按代际失效 = 重复释放 1001、C# 侧 `ReferenceEquals` 判新；**不用旧句柄的保活读数**——`ReverseKeepAliveCount` 只按槽位下标查表，旧槽位可能被第二轮新代理复用，实测旧 A 会读到 1）、C++ 对照导入器（声明自己的源根）的产出在两轮里都注册且落盘、C++ 对照资源释放后 `GetOrLoadResource` 真读盘回读成功、C# 资源 `Deserialize` 抛 1013 且不动批、`ReleaseResource` 后保活 1→0。**怎么把它弄红**：把管线改回 `get_or_create` 式注册 ⇒ `E_IMPORTER_REPLACE`；把 `SerializeAll` 挪回早退之后 ⇒ 第二次扫描后对照资源不再落盘 ⇒ `E_IMPORTER_CONTRAST_FILE_2`；让 C# 的 `NextResource` 复用同一对象 ⇒ `E_IMPORTER_ONE_RESOURCE` / `E_IMPORTER_NEW_OBJECTS`；把着色器导入器的清集合或 `output` 交出的对象改错 ⇒ `E_IMPORTER_SHLIB_BYTES`；把 `kBindingPolicies` 的 11/12 行删掉 ⇒ 阶段一就 `E_IMPORTER_TABLE`。

`TestCSharpAssets` 由 `csharp-resource-asset-foundation` 加入（**第 22 条，`--list` 最后一行，全量里必须排在 `TestCSharpWindowCallbacks` 之前**，因为它依赖 C# 运行时）：C# 侧 `Scripting/Managed/ResourceAssetProbe.cs` 按 `CASCADED_CSHARP_ASSET_PHASE` 阶段机真跑「门面注册两工厂 → 新建填数据 → SerializeAll → 释放 + 自读加载 → 同路径替换 → 失败面 → 渲染消费」，把句柄 / 十六进制字节 / 错误码 / 文本写进 `CASCADED_CSHARP_ASSET_READINGS`；C++ 侧 `TestCSharpAssets` 读同一份读数与磁盘文件断言：落盘字节按 CATX/CAMH 写死格式逐字节对照（贴图 44 字节、网格 116 字节）、加载往返逐字段一致、替换后旧借用句柄经 CSharpHost 的 IResource 反向表 `ReleaseImpl` = 1001、C# 侧失败面的异常类型 + Code + 文本（坏句柄 1001 / 未注册 1014 / 同路径 1014 / 损坏版本、截短文件、缺失文件都是 `AssetFormatException` 且旧条目仍在 / Serialize 两段式：首次哨兵字节原样 + 二次 1014 带 1012 原文）、原生直检门面六条（错误通道读数，不向外抛），以及两后端离屏像素（纹理三角形 bg=(0,0,255,255) center=(0,255,0,255)；网格索引绘制 bg 同上 center=(255,0,0,255)）。**怎么把它弄红**：删掉门面 `CreateResource` 的同路径守卫 ⇒ `same_path_code` / `E_ASSET_NATIVE_SAME_PATH`；把 `AssetDatabase` 的 IO 包装去掉 ⇒ `missing_type` 变成 `FileNotFoundException` ⇒ `E_ASSET_READING`；把坏句柄的 1001 改成 1014 ⇒ `bad_handle_code`；改 `Texture2D.Serialize` 任一字段顺序 ⇒ `E_ASSET_TEXTURE_BYTES`；删 `kBindingPolicies` 门面行 ⇒ 阶段一取表失败（1.3 红态）。读数存档：`openspec/changes/csharp-resource-asset-foundation/evidence/4.2-用例-*.json` 与 `4.2-用例日志.txt`。

`TestCSharpResourceFactory` 由 `csharp-reverse-interface-binding` 加入（**第 20 条，全量里必须排在 `TestCSharpWindowCallbacks` 之前**，因为它依赖 C# 运行时）：C# 侧 `Scripting/Managed/ResourceProbe.cs` 按 `CASCADED_CSHARP_RESOURCE_PHASE` 阶段机真跑"造 C# 工厂 / 造 C# 资源 / 制造失败 / Dispose / 报计数"，把句柄与读数写进 `CASCADED_CSHARP_RESOURCE_READINGS` 给的文件；C++ 侧读同一份文件并断言 —— C# 工厂经句柄注册（`RegisterFactory(typeName, handle, 借用指针, 释放回调)`：注册表保留句柄、持借用指针，强引用仍在创建模块的句柄表里，所以注册后同一句柄仍解析到同一个代理；tester 经 宿主隔离驱动的 `EngineApi::get_interface_api` 两段调用（9/10） 取 **CSharpHost 的**反向函数表，resolve/release/keepalive 都走表里函数指针，不调 tester 自己那份产物函数）、按类型名运行时 `CreateResource` 造 C# 资源、写路径往返钉死 `{0xDE,0xAD,0xBE,0xEF}`（长度 4、提交 1 次）、`Deserialize` 抛 1013、`Serialize` 失败落槽且下一次调用抛 1012（含原始文本、失败那次不写批）、非注册线程 1005 且 C# 覆写调用数不涨、`Create` 抛异常/返回 null 都不注册空（`HasResource` false、第二次重调 Create 计数 2）、未注册类型明确报错、C++ 原生工厂对照写死 `{0x11,0x22,0x33}`、寿命两档（C# Dispose 报 0 再 1001、按路径仍是同一实例、保活计数 1→0）。**怎么把它弄红**：把代理 `Serialize` 的失败分支改成继续 `Write` ⇒ `E_REVERSE_FAIL_WROTE`；C# Dispose 改成什么都不做 ⇒ `E_REVERSE_DISPOSE_AGAIN`；`CreateResource` 不查 nullptr ⇒ `E_REVERSE_CREATE_NULL`；把 `kBindingPolicies` 里 9/10 行删掉 ⇒ 阶段一就 `取 IResourceFactory 反向函数表失败`。

`TestEditorAssetBrowser` 由 `editor-asset-browser` 加入（**第 23 条；必须独立进程跑** —— 编辑器服务是进程级一次性状态机，`TestEditorWindowPanel` 收尾会主动停服务，两个编辑器用例同进程不能共存，所以它**不进全量同进程顺序跑**，只按 `--test TestEditorAssetBrowser` 跑）：用例自建临时工程根 + 内容根 `CAResources` 并预置五个源文件叶子（`Docs/Notes.txt` 未知扩展名 → kind=file、`Game/Extra.cs`、`Game/GameEntry.cs`、`Images/Foo.png`、`Shaders/Foo.slang`）与空的资源根 `CAAssets`，内容根里另放三个产物（`Build/GameScripts.dll`、`Build/Probe.shLib`、`Build/Probe.tex`）；起编辑器服务后用 WebSocket 发 `list-assets`，断言**两项（path / kind）**逐条等于写死期望（path 相对内容根）、**条目只有这两字段**（出现 sizeBytes/modifiedUtc/registered/children/nodeId 任一判红，editor-code-source-display §5 极简裁定）、**三个产物一条都不出现**（隐藏依据是 kind）；向内容根写一个 `Shaders/Bar.slang` 再枚举 ⇒ 条目 +1 且收到恰好一条 `assets-changed(added=1, removed=0)`（不带 objectId）；把工程根切到只有空内容根的目录 ⇒ `ok=true` 且 `assets` 空数组；根非法 / 目录不存在 / 根空串 / `CASCADED_EDITOR_SELFTEST=no-facade`（跳过门面绑定）四种"根不可用"各回 `E_ASSET_ROOT` 且 10 秒内都等到该 requestId 的 result（证明枚举异常没有穿出到 `Host.Tick` 外层 catch 造成客户端静默挂起）；最后按读数文件里该 requestId 那一帧的 `cmdCalls` 断言门面调用 = **1**（只 `GetResourceRootPath`，极简后不再每文件 HasResource）、`lastCmd=list-assets`、`mode=main-thread`。**怎么把它弄红**：漏枚举一个文件 / 种类映射错 ⇒ 两项期望不符；条目多出 sizeBytes/registered 等字段 ⇒ 两字段检查红；不广播 `assets-changed` ⇒ 事件断言收不到；空目录当错误回 ⇒ 空态断言红；门面调用不 `NoteNativeCall` ⇒ `cmdCalls` 不等于 1；枚举异常穿出去 ⇒ 对应的 requestId 等不到 result（`E_ASSETBROWSER_RESULT`）。读数存档：`openspec/changes/editor-asset-browser/evidence/4.1-*.txt` 与 `openspec/changes/archive/2026-11-25-editor-code-source-display/evidence/5.4-TestEditorAssetBrowser.txt`。

`TestWebRenderSpike` 由 `editor-web-render-spike` 加入（**第 24 条，`--list` 最后一行；必须独立进程跑** —— 同一个"编辑器服务是进程级一次性状态机"的理由，**不进全量同进程顺序跑**，按 `--test TestWebRenderSpike --backend d3d12` 与 `--backend vulkan` **各跑一次**）：C++ 侧经**非绑定面原生接口** `graphics_backend::IWebRenderSpikeProvider`（模块实例名 `WebRenderSpike`，不进 CodeGen、不改 `GPUTexture` 绑定面）建 256×256 共享纹理/图像并渲染固定特征图案（背景绿 `(0,255,0,255)` + 中心红三角 `(255,0,0,255)` + 四角红标记 + 顶边 16 位帧序号）；后端各一份助手：D3D12 走 `D3D12_HEAP_FLAG_SHARED` + `CreateSharedHandle` + `OpenSharedHandle` 第二消费者，Vulkan 走 `VK_KHR_external_memory_win32` 句柄 + `VkImportMemoryWin32HandleInfoKHR` 第二消费者 + `vkCmdCopyImageToBuffer` 读回（助手自建同一物理设备的 VkDevice —— 后端设备创建未启用该扩展，而本 change 不改后端公共代码；设备不支持时明确记录并退 CPU 读回）。断言：句柄非空、第二消费者读回的字节与本设备读回**逐字节一致**、七点多点采样与帧序号位正确、帧 1 与帧 2 的整图哈希不同（帧序号真的进了像素）。然后设 `CASCADED_EDITOR=1` + `CASCADED_EDITOR_SPIKE=web-render` + 专用端口 18393 + 独立 WebView2 数据目录起编辑器服务（托管侧建**全客户区单 WebView2 控制器**加载 `spike.html`，关控制器仍先于 `hostfxr_close`），自己当 WebSocket 客户端把三帧 RGBA 像素 + 原生整图哈希 + 七点采样推给原型页，并读服务端读数判红绿：`spikePage=1`（原型页握手）、`spikeMatched` 逐帧递增、`spikePath=cpu-readback` 与运行读数里的 `path=cpu-readback`、`webview2Version` 非空；不一致 → `E_WEBCANVAS_MISMATCH`，canvas 尺寸/布局/可见性不合法 → `E_WEBCANVAS_DISPLAY`，6000ms 没同帧回传 → `E_WEBCANVAS_NOLINE`。**怎么把它弄红**：`CASCADED_EDITOR_SPIKE_SELFTEST=skip-native-render`（不启原生渲染）⇒ 原生侧正控 `E_SPIKE_PATTERN`；`=hide-canvas`（画布 `display:none`）⇒ `E_WEBCANVAS_DISPLAY`；`=local-red`（网页本地画红）⇒ `E_WEBCANVAS_MISMATCH`；`=no-line`（页面照收帧但不回传）⇒ `E_WEBCANVAS_NOLINE`；把 `spike-frame` 的 `path` 改成别的值 ⇒ `E_SPIKE_PATH`；帧序号不进像素 ⇒ `E_SPIKE_FRAME_BITS`。读数存档：`openspec/changes/archive/2026-11-24-editor-web-render-spike/evidence/3.1-*.txt`（D3D12）与 `5.3-*`（Vulkan）。

`TestSourceImporters` 由 `source-importers-png-obj` 加入（**第 25 条；必须独立进程跑** —— 同编辑器服务一次性状态机理由，**不进全量同进程顺序跑**，按 `--test TestSourceImporters --backend vulkan` 跑）：C++ 设**临时资源根 + 临时工程根的内容根（= 临时源目录）**隔离（防着色器导入器在无色源时产空库覆盖真实 shLib、新资产污染真实 CAAssets），预置五滤波 PNG（`stbi_write_force_png_filter=0..4`，含多 IDAT 拆分）+ RGB PNG + 含四边面立方体 OBJ；门控 `CASCADED_SOURCE_IMPORTERS=1` 下 C# 绑三张反向表 + `ResourceImporterBindings.Create` 造导入器强句柄写读数，C++ 读句柄 → `ResolveImpl` → `ResourceImportingSystem.AddImporter` → `ScanSourceDirectory`（测试驱动接入，C# 无 AddImporter 绑定）。两个导入器（`PngTextureImporter`/`ObjMeshImporter`）**纯 C# 解码/解析**（PNG：全 IDAT 拼接 + DeflateStream raw deflate + adler32/逐块 CRC32 校验 + 五滤波重建，灰度/调色板/16 位/隔行拒绝；OBJ：v 位置 + f 索引 1 基/负索引 + n 边面扇形三角化），**直接 new Texture2D/Mesh** 交迭代器（不经工厂/AssetDatabase，导入器文件五写入口 grep 0），管线 CreateProxy 注册。**NextPath 镜像源相对路径 + 扩展名替换**（`Images/A/Test.png`→`Images/A/Test.tex`）。断言：② 落盘 + **C++ 读裸字节**对拍写死 CATX（头 28+像素）/CAMH（头 32+顶点索引）预期（非 Parse 读回，internal 调不到）+ HasResource 真 + 资产浏览器 list-assets **源条目**（6 条 `.png` + 1 条 `.obj`，path 相对内容根、kind=file）且内容根里预置的 `.tex`/`.mesh` 产物按 kind 隐藏（unified-content-resource-model 3.3 重写：浏览器枚举根从资源根换成内容根）；重导入第二轮新对象（旧句柄 ReleaseImpl==1001）；源变动重建（改源重扫②字节变）；起编辑器前装回真实着色器库（空库会断在 `ShaderLibrary::GetShaderFileInfo` 的 `__debugbreak`）。**怎么把它弄红**：13 个红态——坏 PNG（签名/截断/CRC/adler/灰度/灰度+alpha/调色板/16 位/隔行）+ 坏 OBJ（空网格/索引越界/缺顶点/坏坐标）各「管线边界 1012 + C# 读数点名 AssetFormatException + 临时根字节不变」；门控关零行为（读数无活动+临时根无新文件）；真实 CAAssets 字节不变。抓窗钩子 `CASCADED_SOURCE_IMPORTERS_CAPTURE=<png>`（映射编辑器 capture-dock，不前置）。读数存档：`openspec/changes/archive/2026-11-25-source-importers-png-obj/evidence/3.1-*.txt`。

`TestCodeSourceDisplay` 由 `editor-code-source-display` 加入（**第 26 条；必须独立进程跑** —— 同编辑器服务一次性状态机理由，**不进全量同进程顺序跑**，按 `--test TestCodeSourceDisplay --backend vulkan` 跑）：代码型资产**隐程序集显源文件**，条目**极简两字段 path+kind**（用户裁定「没要求过的字段=幻想」，删 sizeBytes/modifiedUtc/registered/children/nodeId）。临时工程根的内容根 `CAResources` 预置 `Game/GameEntry.cs`、`Game/Tool.cs`、`Shaders/Alpha|Beta|Shared.slang`、`Game/obj` 干扰与 `Build/GameScripts.dll` 产物；资源根 `CAAssets` 预置**两个写死源路径串 shLib**（Vulkan/D3D12 布局）+ 探针 `ShaderLibraries/Browser.shLib`（三者都是产物、不进树）。显示提供者按**类型+路径**注册（`Register(kind,path,provider)`/`Resolve(kind,path)`，精确→种类默认→默认）：shader-library 钉死真实 shLib 路径绑 `ShaderSourceDisplayProvider`（**主线程读 shLib 字节提取源路径串**——PathHash 序列化即字符串，映射 `<内容根>/<路径>.slang`；列表投影不碰文件系统，详情查询由同一提供者回答），csharp-script 注册显示资源 `GameScripts.dll` 绑 `CSharpSourceDisplayProvider`（扫内容根用户 *.cs 排除 obj，128 生成绑定明示略去+取回目录）。断言：① **14 条 = 7 条基线（3 shader-source + 1 shader-source-missing + 2 csharp-source + 1 source-omitted）+ 7 条 shader-module**（asset-browser-v2 1.2 纯加法：每个编译模块一条虚拟子条目 `path=<库文件名>/<源路径>`、kind=shader-module；Vulkan 库 3 + D3D12 库 4），内容根里的 .dll 与资源根的三个 shLib **条目本身**全部按 kind 隐藏、源条目 path（**相对内容根**）/kind 逐条写死、模块条目逐条写死（含 `VulkanShaderLibrary.shLib/Shaders/Missing.slang` 与 `D3D12ShaderLibrary.shLib/Shaders/Shared.slang`）、按 path 去重、obj 与引擎 .cs 不出现、条目只有两字段，且启动日志里注册的显示资源是 `(csharp-script, GameScripts.dll)`（旧 `Scripting.Managed.dll` 不再注册）；② off 开关 `CASCADED_EDITOR_SOURCE_DISPLAY=off` → 5 条内容根源叶子、提供者独有产出 0 条（含 shader-module），翻回 on → 14 条恢复（同进程差分）；③ 内容根缺失 → E_ASSET_ROOT 点名内容根。**怎么把它弄红**：钉死 shLib / 内容根 dll 仍出现 / 源条目缺或多 / 多出 sizeBytes 等字段 / 缺源没标 shader-source-missing / obj 出现 / 显示资源仍注册旧 dll / off 不生效 / 内容根缺失静默空 ⇒ 各对应断言红。抓窗钩子 `CASCADED_EDITOR_SOURCE_DISPLAY_CAPTURE=<png>`（映射 capture-dock，抓窗前内容根增删触发 dock 重拉回 14 条，不前置）。读数存档：`openspec/changes/archive/2026-11-25-editor-code-source-display/evidence/5.4-*.txt`、`5.5-视觉核对.md`。

`TestUnifiedContentModel` 由 `unified-content-resource-model` 加入（**第 27 条，`--list` 最后一行；必须独立进程跑** —— 同编辑器服务一次性状态机理由，还要换资源根 / 工程根，按 `--test TestUnifiedContentModel --backend vulkan` 跑）：一次走完「统一内容根 + 一切皆资源（含脚本）」—— ① **游戏程序集**：引擎 Boot 之后按绝对 exe 目录路径 `Assembly.LoadFrom("GameScripts.dll")`，读数（`CASCADED_GAME_HOOKS_READINGS`）断言 `IGameScript` 实现数 = 1、游戏程序集里引擎命名空间类型数 = 0、引擎 dll 含 `UserScript` = 1、`OnEngineReady`/`OnStart` 各 1 次、`OnUpdate` ≥ 2 次，且游戏侧经 `EngineLog` 写的日志原文（点名 `GameScripts` 与 `GameEntry`）逐字进读数；② **内容根混放树**：临时 `<工程根>/CAResources` 里 `Game/*.cs`、`Shaders/*.slang`、`Images/*.png`、`Docs/Notes.txt` 混放 + `Game/obj` 干扰 + 三个产物（`.dll`/`.shLib`/`.tex`），`list-assets` 恰好 5 条源文件叶子（path 相对内容根、kind 逐条写死），产物与 obj 一条不出现；③ **脚本资源**：门控 `CASCADED_GAME_SCRIPT_IMPORTER=1` 下 C# 造 `ScriptImporter` 强句柄 → C++ `ResolveImpl` → `AddImporter` → `ScanSourceDirectory` → 管线注册 `GameScripts.dll`，`HasResource("GameScripts.dll")` 真、落盘字节与 `bin\GameScripts.dll` **逐字节一致**；④ 空内容根（只有空 `CAResources` 的工程根）⇒ `ok=true` 且 `assets` 空数组。**怎么把它弄红**：删掉 `Host.Boot` 里的游戏程序集加载 ⇒ 读数缺 `game_script_impls` ⇒ `E_UNIFIED_GAME_IMPL`；把 `GameEntry.cs` 从 `CAResources/**/*.cs` 里漏编 ⇒ `IGameScript` 实现数 0（引擎显式失败）；把 `.dll` 映射从 `script` 拿掉或不按 kind 隐藏 ⇒ ②/③ 产物条目出现 ⇒ `E_UNIFIED_HIDE`；把 `CAResources` 改成资源根 ⇒ 5 条期望全不符（`E_UNIFIED_LIST`）。**缺游戏 dll 红态**在进程内构造不出来（Boot 阶段就失败），由主循环移走 `bin\GameScripts.dll` 后启动一个用例构造：期望退出码 3 且日志点名 `GameScripts.dll`。


`TestImGuiBinding` 由 `imgui-editor-framework` 加入（**第 28 条，`--list` 最后一行；必须独立进程跑** —— `IMGUIContext` 的 ImGui 上下文只初始化一次，重复初始化会断言，所以它**不进全量同进程顺序跑**，按 `--test TestImGuiBinding --headless 8` 跑；不带 `--headless` 时只画稳定画面并保持窗口可见，供 2.2 截图）：验首批 `imgui_display::IImGui` 五方法（Begin / End / Button / Text / Checkbox）的**绑定转发链路**。C# 侧 `Scripting/Managed/ImGuiBindingProbe.cs` 在 `Host.Tick` 里经 `get_interface_api` 取表 + 实例（**不**用 `GetInterfaceInstance` 直取），画 `Begin("绑定测试窗")` / `Button("点击我")` / `Checkbox("勾选我")` / `End`，把每帧的 bound / begin / button / checkboxValue 写进读数文件；C++ 侧 `TestImGuiBinding` 包帧（`BeginFrameForTest` → `host.Tick` → `EndFrameForTest` → `PrepareDrawData` / `Draw` → `renderBackend` 执行），用 **`ImGui::GetItemRectMin/Max`**（独立 oracle，不经被测绑定）取按钮/复选框矩形，再用 `io.AddMouseButtonEvent` 在矩形中心注入"按下"与"释放"两帧。测量帧把宿主 Tick 拆成两半：前半 C# 探针故意不 `End`、C++ 立刻读矩形，后半只调 `End` —— 因为 `ImGui::End` 会把 `g.LastItemData` 还原成父级，整帧地"先画后取"取不到控件矩形。C++ 每帧给探针窗口固定尺寸（`SetNextWindowSize(300x120, Always)`，避免新建窗口首帧 Hidden、也避免红态里控件不画时窗口收缩），测量帧后再跑一帧无输入稳定帧（实测在窗口创建后的下一帧注入按下时 Button 不进入 active）；帧序 = 测量按钮 → 稳定 → 按下/释放/回落 → 测量复选框 → 按下/释放/保持。判据：无点击帧 Button=false、按下帧 false、释放帧 true、之后回 false；Checkbox 无点击 false → 释放帧翻转 true 并保持；两个矩形（相对主视口左上）与写死期望差 ≤2px。空图保护：本帧无 stage 且无 present 时不喂 `ExecuteGraph`（后端对空图会 `size()-1` 下溢死循环）：bound=0 直接判 `E_IMGUI_BIND`，bound=1 才判 `E_IMGUI_EMPTY_FRAME`。中文标签需要字体：C# 探针在 `Initialize` 前设 `CASCADED_IMGUI_CJK_FONT=1`（开关语义），`IMGUIContext` 用 **Win32 `GetEnvironmentVariableA`** 读取（不能用 `std::getenv` —— 它读的是启动快照，看不到同一进程里 `SetEnvironmentVariableA` 写入的值），值不是字体路径时依次解析 `simhei.ttf` / `msyh.ttc` / `simsun.ttc` 合并进默认字形图集；缺字体时测试报 `E_IMGUI_FONT`，产品侧只记日志跳过、绝不把非路径值交给 `AddFontFromFileTTF`（否则断言崩溃）。字体生效后按中文真字形量得写死期望 (68,87)-(115,106) / (68,87)-(130,106)。**怎么把它弄红**：删掉 `CSharpHost.cpp` 的 `kBindingPolicies` IImGui 行（或删 `IMGUIContext::Init` 的登记）⇒ C# 取表返 0、读数 `bound=0`、`E_IMGUI_BIND`；把 `ImGuiBinding::Button` 改成 `return false;` ⇒ `E_IMGUI_BUTTON`（有点击仍 false）；把 `ImGuiBinding::Checkbox` 改成 `return value;`（不转发）⇒ `E_IMGUI_CHECKBOX`（注入后不翻转）。读数存档：本 change `evidence/1.2-*` 与 `2.1-*`。

`TestImGuiMultiViewport` 是多原生窗口（ImGui 多视口 / platform viewport）的验证用例（**第 33 条，`--list` 里排在最后一条 `TestImGuiWebViewPanel` 之前；独立进程跑**，按 `--test TestImGuiMultiViewport --headless 12` 跑，交互模式不带 `--headless`）：门控帧路径里 C# 探针画一个**不在** `DockBuilderDockWindow` 分配名单里的 `SceneView Float`（id=7、自己的外部 `GPUTexture`，绿系帧号色），C++ 侧测试门控 `CASCADED_IMGUI_DOCKING_FLOAT_VIEWPORT=SceneView Float` 在它 Begin 之前把窗口设到主视口右边界之外，ImGui 因此为它建独立平台视口、`UpdatePlatformWindows` 调 `Platform_CreateWindow` 开次级 OS 窗口。绿态断言：`GetPlatformIO().Viewports.Size >= 2`、`GetWindowHandles().size() >= 2`、OS 窗口数 = 基线 + 1、次级窗口标题 = `SceneView Float`、浮窗矩形在主视口外且未 dock、主视口捕获中心 = docked `SceneView` 当帧写死色、次级视口捕获中心 = 浮窗纹理当帧写死色（两者互异）、两窗 RT 句柄互异、中央节点矩形与浮窗出现前一致；两张捕获图落 `test_output/TestImGuiMultiViewport_viewport0_<后端>.png`（主窗）与 `..._viewport1_<后端>.png`（次级 OS 窗口）。红态：`CASCADED_IMGUI_DOCKING_FLOAT_INSIDE=1` 把浮窗放回主视口内 ⇒ 合并回主视口、视口数与绘制窗数回到 1、次级 OS 窗口被销毁（OS 窗口数回到基线）；再放回外面 ⇒ 恢复 2。**怎么把它弄红**：去掉 `ViewportsEnable` 或让窗口始终落在主视口内 ⇒ `E_MULTIVIEW_VIEWPORTS`；浮窗被 DockBuilder 分配进节点 ⇒ `E_MULTIVIEW_DOCK`；次级视口不绘制/不捕获 ⇒ `E_MULTIVIEW_DRAWN` / `E_MULTIVIEW_FLOAT_PIXEL`；浮窗复用主窗纹理 ⇒ `E_MULTIVIEW_RT`。交互模式下主窗标题 `ImGui Docking Test`、次级 OS 窗口标题 `SceneView Float`，两份窗口都持续渲染，供 PrintWindow 分别抓取。

`TestImGuiDockingFrame` / `TestImGuiDockingLayout` / `TestImGuiSceneViewSpike` / `TestImGuiDockingSceneView` 由 `imgui-docking-sceneview` 加入（**第 29–32 条，`--list` 里排在最后一条 `TestImGuiMultiViewport` 之前，顺序即「帧 → 布局 → spike → SceneView」；四条都必须独立进程跑** —— `IMGUIContext` 的 ImGui 上下文只初始化一次，故**不进全量同进程顺序跑**，分别按 `--test <名字> --headless 4` / `--headless 4` / `--headless 4` / `--headless 8` 跑）：`TestImGuiDockingFrame` 验门控新帧路径相位（C++ 独立相位标记 + 共享帧号读出 `newframe→dockspace→onframe-begin→onframe-csharp→onframe-end→render`，C# tick = call；未注册回调空态不崩不调 C#；门控关 C# 计数与 demo 纹理视图不变；红态 `E_DOCKING_PHASE` = OnFrame 挪到 dockspace 前）；`TestImGuiDockingLayout` 验 C++ 默认布局（editor-unity-layout 起为 Unity 风格：Hierarchy 通高左栏、Inspector 通高右栏且与左栏等宽 ±1px、SceneView 中央、Console 在 SceneView 下方；四窗 docked 标记；红态 `E_DOCK_FLOAT` = 去掉 dockspace 提交后窗矩形浮动、节点=无）；`TestImGuiSceneViewSpike` 验跨图排序（绿态三帧场景中心 = 捕获中心 = 写死当帧色；红态①未渲 = 场景 RT 中心 `(0,0,0,0)` + 零哈希 + 捕获无当帧色，红态②后渲 = 采样到旧帧色、补渲下一帧才可见）；`TestImGuiDockingSceneView` 验 SceneView 显示与可测 demo（捕获中心 = 写死当帧色、返回矩形 = C++ 独立 oracle、RT 尺寸对齐、零尺寸跳过计数 0→1、三红态互异；并含 5.2 双 SceneView：两窗各自当帧色，共用一张 RT 时 `E_SCENEVIEW2_SHARED` 判红）。读数存档：`openspec/changes/archive/2026-11-29-imgui-docking-sceneview/evidence/` 的 `1.1-*` / `2.1-*` / `3.1-*` / `5.1-*` / `5.2-*`（含 `5.2-截图.png` 与 `6.2-截图.png`）。**怎么把它弄红**：门控帧里把 OnFrame 挪到 dockspace 前 ⇒ `E_DOCKING_PHASE`；布局去掉 DockBuilder 提交 ⇒ `E_DOCK_FLOAT`；C# 侧不渲场景 ⇒ SceneView 红态①（场景 RT 零 + RT 空哈希 + 捕获无当帧色）；把 C# 渲染延迟到 Draw 之后 ⇒ 红态②（采样旧帧）；两张 SceneView 共用一张 RT ⇒ `E_SCENEVIEW2_SHARED`；零尺寸时静默绑字体纹理 ⇒ 零尺寸显式态断言红。

`TestImGuiWebViewPanel` 由 `imgui-webview-spike` 加入（**第 34 条，`--list` 最后一行；必须独立进程跑** —— `IMGUIContext` 的 ImGui 上下文只初始化一次 + 门控帧路径独占，故**不进全量同进程顺序跑**，按 `--test TestImGuiWebViewPanel --headless 8` 跑，Vulkan 与 D3D12 各跑一次）：窗口模式 WebView2 挂在**主窗 HWND** 上（`Scripting/Managed/Editor/WebViewPanelHost.cs`，imgui-asset-browser 1.2 起是 spike 与资产浏览器两个探针共用的通用宿主），子 HWND 用 `SetWindowPos` 摆屏外（x=10000、保持 visible），UDF 固定 `<统一临时根>\cascaded-imgui-webview-spike`，等待上限 **40 秒**+每帧 **5ms sleep**；像素桥 = `CapturePreviewAsync(PNG)` → 纯 C# `PngDecoder` 解码 → `CreateGPUTexture`(RGBA8 480x320) 上传 → `IImGui.SceneView("WebView", 0, tex)` 画进 ImGui 窗（`Scripting/Managed/WebViewPanelProbe.cs` 在门控帧路径的 `OnFrame` 里调）；输入 = 悬停时经 **CDP** `CoreWebView2.CallDevToolsProtocolMethodAsync("Input.dispatchMouseEvent", …)` 注入移动/按下/释放/滚轮（Puppeteer 同款自动化通道；**PostMessage 合成窗口消息实测无效** —— 坐标命中按钮、消息发出去了页面点击计数仍 0，U1' 因此改判 CDP），坐标按「`io.MousePos` − 内容区原点」换算成网页 CSS px（`ShouldDetectMonitorScaleChanges=false` + `RasterizationScale=1.0` 后 CSS=物理 480x320，与 design D3 一致）。测试页是 data: URL 内嵌 HTML（底 `#0000FF`、按钮 `#FF0000` 固定 `left:20px;top:20px;width:120px;height:60px`、点击 → `#00FF00` + 计数 ++、hover 无样式、按钮无文字）。绿态判据写死：解码后 PNG 中心 `(0,0,255,255)`、`webview_png_size=480x320`、页面 `480x320`、`ExecuteScriptAsync` 读到的按钮矩形 `20,20,120,60`、ImGui 捕获 RT 上按钮区 `(255,0,0,255)` / 底区 `(0,0,255,255)`、注入点击后页面计数 `==1` 且按钮区 `(0,255,0,255)`、只注入移动不变色、非悬停不注入（其它窗点击计数不变）、捕获计数键 `webview_capture_ok/fail/skip` + `webview_capture_frame` 缺一个判红。红态：①`CASCADED_IMGUI_WEBVIEW_RED=no-host`（门控不建 WebView2 ⇒ 窗区域 `(17,17,17,240)`，实测校准值 —— ImGui 窗背景 0.06/0.94 混在空 dock 节点背景 51 上）；②进程内 `no-forward` 模式（重新导航后点击 ⇒ 计数 0 且按钮仍红）；③进程内 `blank` 模式（显式白底负控页 ⇒ 区域 `(255,255,255,255)` ≠ 测试页蓝，不用 about:blank —— 它跟随浏览器深色模式渲成 `(18,18,18)`）；`CASCADED_IMGUI_WEBVIEW_RED=no-runtime` 验运行时缺失时显式错误（错误码 `E_WEBVIEW_RUNTIME_MISSING` + 门控名），不是静默黑屏。**怎么把它弄红**：谁把 `SceneView` 换成自绘/空窗 ⇒ 绿态按钮/底区像素不符（`E_WEBVIEW_BUTTON_PIXEL` / `E_WEBVIEW_BACKGROUND_PIXEL`）；不注入 CDP ⇒ `E_WEBVIEW_CLICK_FORWARD`，注入了但页面不响应 ⇒ `E_WEBVIEW_U1`（坐标已命中、计数不变 —— 报主循环议其它注入）；捕获每次失败 ⇒ `E_WEBVIEW_FIRST_CAPTURE`；不写计数键 ⇒ `E_WEBVIEW_CAPTURE_KEYS`；PNG 尺寸被 DPI 缩放 ⇒ `E_WEBVIEW_PNG_SIZE`。**U1'（已裁决）**：PostMessage 合成鼠标消息被实测证伪（坐标命中、计数仍 0），改用 CDP `Input.dispatchMouseEvent`；若 CDP 也不响应，用例以 `E_WEBVIEW_U1` 判红并报主循环，不静默降级。**交互停留模式（4.2 截图验收用）**：不带 `--headless` 且设 `CASCADED_IMGUI_WEBVIEW_HOLD=red|green` 时，用例先跑到网页像素上屏（green 档再经 CDP 注入一次点击、等页面计数==1 且按钮变绿），然后停在该画面上持续渲染（16ms/帧、每 120 帧一行心跳读数）直到关窗，供 `PrintWindow` 抓窗核对蓝底红按钮 / 点击后绿按钮；不设 HOLD 时非 headless 行为不变（跑完整确定性流程后退出）。**交互模式鼠标（2026-11-30 起）**：非 headless 不再注入合成鼠标、清空注入环境变量，真实鼠标经 `UpdateSystem` 泵进 ImGui（可点可拖）；headless 注入路径不变。读数存档：`openspec/changes/archive/2026-11-30-imgui-webview-spike/evidence/`。

`TestImGuiAssetBrowser` 由 `imgui-asset-browser` 加入（**第 35 条，`--list` 最后一行；必须独立进程跑** —— `IMGUIContext` 的 ImGui 上下文只初始化一次 + 门控帧路径独占，且编辑器服务是进程级一次性状态机，故**不进全量同进程顺序跑**，按 `--test TestImGuiAssetBrowser --headless 8` 跑）：① **仅后端模式**（1.1）：`CASCADED_EDITOR_SHELL=off` + 专用端口 18490 起服务 —— 窗口计数只增本用例测试窗那 1 个（无壳窗）、托管读数 `state=running` 且 `shell=off`、`objects/controller/nav/dockController/dockNav` 全 0、HTTP `/assets.html` 200、WS `list-assets` 返回真实 62 条（口径 29 文件 + 1 条 `source-omitted` + 32 个 `shader-module`，两库各 16，`SOURCE_DISPLAY=on`）；② **资产浏览器窗**（2.1）：`AssetBrowserProbe` 用通用宿主加载 `http://localhost:18490/assets.html`，`IImGui.SceneView("资产浏览器", 1, tex)` 三参单调用（scene id=1），C++ `IMGUIContext.cpp` 的 DockBuilder 名单把它分配到**底部单节点**（editor-unity-layout 起与 Console 同节点页签；本用例只画资产窗，节点里只有这一个窗，截图能拍到资产页）；oracle = `ExecuteScriptAsync` 读页面真值（条目数 / 顶层目录名 / 各目录 `details.open` / 可见行数 / 计数文本 / 元素矩形 / 连接状态，asset-browser-v2 起追加选中行 / 详情文本 / 每库模块子行数 / 过滤串 / 首个可见文件行），断言条目 62、顶层目录含 Shaders/Game/Images、常规目录全展开（open 全 1）、可见 30 行（32 个 `shader-module` 在默认折叠的两个库目录里，不计可见）、summary「共 62 条」、PNG 与页面尺寸都 480x320、计数键 `asset_capture_ok/fail/skip` 与 `webview_capture_ok/fail/skip` 缺一个判红；③ **可点树完整转发链**（3.1）：按 oracle 给的 Shaders summary 矩形 → 换算 ImGui 内容区坐标 → `io.AddMousePosEvent`/`AddMouseButtonEvent` 注入 → 探针经 CDP 转发 ⇒ `details.open` 1→0、可见行 30→6、`asset_forward_down/up` 增量 > 0；临时 fixture 根（统一临时根下镜像结构 3 条，`SOURCE_DISPLAY=off`）写 `Shaders/__probe__.slang` → 点刷新按钮 → 条目 3→4，删除 → 点刷新 → 回 3（点刷新 = 页面发 `list-assets`，非磁盘监听）；仓库 `CAResources` 全程只读。红态：`CASCADED_IMGUI_ASSET_BROWSER_RED=no-service`（无服务 ⇒ `E_ASSETBROWSER_NAV_FAILED` 且 `asset_nav=0`）、`=nav-503`（探针自起 503 服务 ⇒ 5xx **判导航失败**，`asset_nav=0`、`asset_nav_http=503` —— 旧实现只判 `IsSuccess` 会把错误页当成功）、`=blank`（显式白底页 ⇒ 区域 `(255,255,255,255)` 且 oracle 读不到目录名，双条件）、`=no-forward`（不注入 ⇒ 点击后 open 仍 1、可见仍 30、`forward_down` 不变）；1.1 的红态用产品侧构造器 `CASCADED_EDITOR_SHELL_SELFTEST=ignore-off`（off 仍建壳 ⇒ 窗口计数/controller 判红）与 `=stay-starting`（读数退回旧判据 ⇒ `state=starting` 判红）。交互 HOLD（4.2 截图视觉验收）：不带 `--headless` + `CASCADED_IMGUI_ASSET_BROWSER_HOLD=1` 时真实资产树显示后停在那一帧持续渲染，PrintWindow 抓窗核对（Shaders/Game/Images 与 `GameEntry.cs`），关窗结束。**交互模式鼠标（2026-11-30 起）**：非 headless 运行不再注入合成鼠标（`io.AddMousePosEvent/AddMouseButtonEvent` 只在 headless 确定性路径排），并清空注入环境变量让探针回退到真实窗口鼠标——交互窗里真实鼠标可点树（经 CDP 转发进网页）、可拖窗口标签（含拖出主窗生成平台视口）；headless 判据的注入路径不变。**怎么把它弄红**：off 门控不生效仍建壳 ⇒ `E_ASSETBROWSER_SHELL_WINDOW`；off 读数停在 starting ⇒ `E_ASSETBROWSER_EDITOR_READY`；没有真实树/条目数不是 30 ⇒ `E_ASSETBROWSER_TREE_COUNT`；`SceneView` 换成自绘或空窗 ⇒ `E_ASSETBROWSER_DISPLAY`；点击不转发（或直发 CDP 绕过 `io` 注入）⇒ `E_ASSETBROWSER_FORWARD` / `E_ASSETBROWSER_COLLAPSE`；503 当成功 ⇒ `E_ASSETBROWSER_RED503_NAV`；白底页读到目录名或像素不白 ⇒ `E_ASSETBROWSER_RED3_TREE` / `E_ASSETBROWSER_RED3_PIXEL`；刷新不走点按钮 ⇒ `E_ASSETBROWSER_REFRESH_ADDED`。读数与红态证据进 `openspec/changes/archive/2026-11-30-imgui-asset-browser/evidence/`。

`TestEditorImGuiShell` 由 `editor-imgui-shell` 加入（**第 36 条，`--list` 最后一行；必须独立进程跑** —— `IMGUIContext` 的 ImGui 上下文只初始化一次 + 门控帧路径独占 + 编辑器服务是进程级一次性状态机，故**不进全量同进程顺序跑**，按 `--test TestEditorImGuiShell --headless 10` 跑）：① **C++ 帧宿主**（1.1）：用例自己建窗、登记窗口实例、初始化 `IMGUIContext` 并每帧照 `RunGatedDockingFrame` 的序列驱动（`UpdateSystem → 宿主 Tick → UpdateIMGUI → PrepareDrawData → Draw → Present → ExecuteGraph`），从读数文件读 `shell_ui_handle` 经反向表 `ResolveImpl` 取代理后 `SetFrameCallback` 注入 —— 断言 `shell_onframe` 每帧 +1、五窗（SceneView / 资产浏览器 / Hierarchy / Console / Inspector）经 C++ `GetWindowRect` + `IsWindowDocked` 存在、`GetDockSpaceRootRect` 有 dock 主机、默认布局值断言（`shell_dock_node_asset == shell_dock_node_console`、`cef_tab_visible=1`、`hierarchy.x < sceneview.x < inspector.x`、左右栏宽相等 ±1px）、窗口计数不超基线（无 WebView2 壳窗）、编辑器读数 `state=running` + `shell=off` + `controller/dockController=0`（UI=imgui **强制**仅后端）；② **场景与资产面板**（2.1）：`SceneView`（scene id=0）经 `DockingSceneTarget` 外部纹理渲三红顶点三角 + 清屏 `(0,0.5,0,1)`，C++ 捕获整帧后按内容区四点背景 `(0,128,0)` + 中心 `(255,0,0)`（容差 ±2，**不是**探针的 `(0,255,0)`）、`shell_scene_rt` 与内容区 1:1（`SetWindowSize(1000,640)` 后再核一次重建）；资产面板（scene id=1）复用 `AssetBrowserProbe` 嵌入模式加载 `assets.html`，断言真实 62 条（30 基线 + 32 个 `shader-module`）、顶层含 Shaders/Game/Images、summary「共 62 条」（oracle 第 11 段追加 `#asset-tree` 可视矩形，供「目录行是否真的在可点视区内」判定；asset-browser-v2 追加 11-16 段选中/详情/模块数/过滤串/首个可见文件行，既有 0-10 段语义不变，`ApplyHandshake` 兼容 10/11/17 段）；③ **CEF 帧节奏与输入**（4.2 换血，语义保持、机制换 CEF 链）：D1a 动态页上 10 个宿主帧内 `cef_frame_count` 至少 +1 且不超过 `cef_callback_count` 的增量（帧计数由 CEF 回调驱动、不是宿主帧伪造）、帧计数连续前进 ≥100（旧「捕获帧差 ≥30」的等价物）；`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 设 8 之后读数里**不再出现** `asset_capture_interval` / `shell_capture_interval`（旧「配置 8 / 300」两组随键退役删除，键复活即判红）；点 Shaders 折叠（open 1→0，经 CEF 原生 `SendMouse*`：主视口相对坐标 → CEF 视图坐标，注入帧 `cef_input_inject_frame` → 反映帧 `cef_input_reflect_frame` 差 ≤2；CEF 视图尺寸跟随面板内容区（3.3），页面坐标按 oracle 的 `window.innerWidth/innerHeight` 与内容区宽高折算；CEF 阶段把测试窗改到 1800×900 使 assets 树行在可视区内）、连续交互 6 秒 `IsHungAppWindow(主窗)==0` 且 `shell_pump`/`shell_onframe` 增长、读数键齐全（六窗/内容区/`shell_cef_frame_count`/`cef_callback_count`/`cef_onframe_ready`/平台视口/泵计数，缺一键判红）、`CASCADED_EDITOR_STOP=1` 后 `shell_shutdown=1` + `cef_closed=1` + `cef_browser_closed` 读数 + `shell_udf_cleanup` 非 `-`（UDF 残留检查如实记 `removed`/`absent`/`partial:N`，平台锁文件是既有行为，不判失败）。换锚对照见 `cef-realtime-web-panel` 的 `evidence/4.2-换血对照.txt`。红态/负控（`CASCADED_EDITOR_SHELL_SELFTEST`）：`no-frame-host`（帧宿主不注入回调 ⇒ 用例必须失败并点名 `E_EDITORSHELL_NO_ONFRAME`）、`no-ui`（不设 UI 起仅后端 ⇒ 无 `shell_*` 读数、窗口计数不增）。交互模式（不带 `--headless`）持续渲染四窗供 PrintWindow 截图（主循环做视觉验收），另验真实滚轮（探针经窗口系统滚动回调 → CDP 转发，`assets.html` 树滚动、Shaders 从视口外进入视口）与单滚动条（SceneView/资产/占位窗一律 `ImGuiWindowFlags_NoScrollbar`；网页自身滚动条拖动不响应是合成事件的平台限制，可用路径是滚轮），关主窗退出。**截图保持模式（cef-realtime-web-panel 5.2，测试侧钩子）**：交互模式（不带 `--headless`）下若外部**显式**设了 `CASCADED_CEF_PANEL_URL`（例如 D1a 动态页，用于"间隔 ≥30 回调帧的两张面板截图"）或 `CASCADED_CEF_GATE`（例如 `no-cef-init`，用于"面板显式错误态"截图），用例保留该 URL/门控、跳过 assets.html 内容断言与读数键/帧计数断言，直接进入交互保持循环供 PrintWindow 截图，关窗后正常关停；两个变量都不设时默认路径逐字不变，headless 路径逐字不变（截图模式不做内容判据，红态断言仍由 headless 门控跑承担）。

`TestEditorAgentControl` 由 `editor-agent-control` 加入（**第 39 条，`--list` 最后一行；必须独立进程跑** —— 编辑器服务是进程级一次性状态机，本用例还要开关 agent 门控、最小化窗口，故**不进全量同进程顺序跑**，按 `--test TestEditorAgentControl --backend vulkan` 与 `--backend d3d12` **各跑一次**）：走编辑器服务的 WebSocket 协议（端口 18492）把 `ui-screenshot` / `ui-action` / `ui-query` 三条 agent 命令全断言一遍，**红态全部走请求 args 的 `selftest` 字段**（不用环境变量、不用编译宏）。断言：① 门控关（进程内清 `CASCADED_EDITOR_AGENT`）⇒ 三命令各回 `E_AGENT_DISABLED`、message 点名门控名、`nativeCalls` 零增量；② `ui-query` 回分组 JSON（`tick`/`cpp`/`shell`/`page` 四段齐全），响应 `tick` 对应的读数块（`agent_tick=<tick>` 起、`agent_block_end=1` 止）里的同名键与 `cpp` 组**逐字一致**（实测比到 16 个键）；③ `ui-screenshot{window}`：PNG 用 `stbi_load` 解得开、尺寸 == 主窗客户区、**内容自证**（SceneView 区绿 `(0,128,0)`/红三角 `(255,0,0)` 各按容差 ±2 计数，资产面板区颜色数 > 1 —— 判据只看画面内容，不需要前台参考图）；④ `ui-screenshot{panel:资产浏览器}`：PNG 尺寸 == 该窗矩形（±1px）；⑤ 红态 `selftest=wrong-src`：同一套特征采样必须判红（绿 0 点、红 0 点、颜色数 1）；⑥ `ui-action{expression}` 的 page-eval 选中 `Shaders/FinalBlit.slang` ⇒ `ui-query` 的 `page.selected` 对账；⑦ `ui-action{target:Console}` 的 select-tab ⇒ `shell.cef_tab_visible` 1→0，`{target:资产浏览器}` 切回 ⇒ 0→1（零 OS 输入，注入走 `ImGuiIO::AddMousePosEvent/AddMouseButtonEvent`）；⑧ 红态 `selftest=no-inject`：页签没切（应答 `selected` 仍是「资产浏览器」、`cef_tab_visible` 仍 1）；⑨ 红态 `selftest=stale-query`：应答 `shell.cef_tab_visible=1` 落后于读数当前值 0 ⇒ 同 tick 对账判红；⑩ 最小化窗口 ⇒ `ui-screenshot` 回 `E_AGENT_MINIMIZED` 且应答里**没有** `path`（不是空图也不是旧图），还原后继续。**怎么把它弄红**：门控关不拒 ⇒ `E_AGENTCONTROL_GATE_OFF`/`E_AGENTCONTROL_GATE_NAME`/`E_AGENTCONTROL_GATE_NATIVE`；不写 `agent_tick` 块或同名键对不上 ⇒ `E_AGENTCONTROL_QUERY_BLOCK`/`E_AGENTCONTROL_QUERY_RECONCILE`；截图尺寸/内容不符 ⇒ `E_AGENTCONTROL_SHOT_SIZE`/`E_AGENTCONTROL_SHOT_SCENE`/`E_AGENTCONTROL_SHOT_PANEL`；panel 裁剪偏 >1px ⇒ `E_AGENTCONTROL_PANEL_SIZE`；wrong-src 仍采到特征色 ⇒ `E_AGENTCONTROL_WRONGSRC_RED`（判据不是恒真）；注入被吞/被宿主的合成鼠标覆盖 ⇒ `E_AGENTCONTROL_TIMEOUT`（本用例已显式 `frameHost.syntheticMouse = false`，那是实测踩过的坑）；最小化回空图/旧图 ⇒ `E_AGENTCONTROL_MIN_MINIMIZED`。读数与红态证据：`openspec/changes/archive/2026-12-06-editor-agent-control/evidence/3.1-*.txt`。

`TestCefWebPanel` 由 `cef-realtime-web-panel` 加入（**第 37 条，`--list` 最后一行；必须独立进程跑** —— `IMGUIContext` 的 ImGui 上下文只初始化一次 + 门控帧路径独占 + 编辑器服务是进程级一次性状态机 + CEF 进程级单例，故**不进全量同进程顺序跑**，按 `--test TestCefWebPanel --headless 10` 跑）：① **实时性**：`CASCADED_CEF_PANEL_URL` 指向 `Test/CefOsrSpike/resources/test-page.html`（D1a 动态页），C++ 侧从进程内 `ICefPanel`（模块实例 `CefPanel`）读 `FrameCount`/`LatestTexture`，每收到一帧就按**实际纹理尺寸**（CEF 视图跟随面板内容区，3.3；不再固定 1280×720）`Readback` 整张纹理并解码 16 位帧计数器条纹（画布 1280×720 由 CSS 缩放到视口，采样点按纹理/画布比例换算）；断言 120 个回调帧里条纹单调不倒退且至少前进 100（同一张静态图/旧帧缓存会立刻判红）。①b **视图跟随**（3.3）：CDP oracle 读 `window.innerWidth/innerHeight`，与 `cef_view_rect` 宽高逐值相等（容差 ≤1 物理像素）；视图与纹理也必须是内容区尺寸；改窗口尺寸（1000×640）后再核一次；红态 `CASCADED_CEF_GATE=no-view-follow` 必须让尺寸判据判红（`E_CEFWEBPANEL_VIEW_MATCH`）。② **内容**：切到 `assets.html`，C# 迷你 CDP 客户端（`CefCdpClient`：`HttpClient /json/list` + `ClientWebSocket Runtime.evaluate`）读 `AssetTreeScript`，断言条目数 62（30 基线 + 32 个 `shader-module`）、顶层目录含 Game/Images/Models/Shaders、资产树可见、计数文本「共 62 条」。②b **asset-browser-v2 3.1 新增断言**（同一条 CEF 链）：模块数——后端读数 `asset_modules_vulkan`/`asset_modules_d3d12` 各 16，DOM 库目录子行数（`cef_tree_module_counts`）逐值相等；选中+详情——CEF 原生单击第一个可见文件行 ⇒ `cef_tree_selected` 与 `cef_tree_details_path` 都是该 path、详情文本含路径，并用测试侧 `list-assets` + `asset-details` 的后端读数对照（路径/大小/mtime 或 library/sourcePath/sourceExists），不存在路径回 `E_ASSET_DETAILS`；过滤——测试侧从 `list-assets` 独立计算命中数（小写子串 `slang`），经 CDP 注入 `#asset-filter` 后可见叶子数 == 该命中数、计数文本「命中 X / 共 62 条」，无命中串显示「无命中」、清空还原 30 可见，刷新后重放过滤串（编辑器读数 `cmds` 累计条数增长证明这次重拉真的执行；`cmdRequest` 是各客户端自己的 requestId，跨连接不可比较）；过期丢弃——单次 `Runtime.evaluate` 同步点两条目 + `MutationObserver` 记录 `#asset-details` 文本序列，序列长度必须 1 且只含第二条，未按 requestId/path 对账的实现会留下两条 ⇒ 判红。③ **输入**：headless 经 `CASCADED_CEF_PANEL_MOUSE*` 注入主视口相对坐标，C# 换算成视图坐标后调 CEF 原生 `SendMouseClickEvent`/`SendMouseWheelEvent`（页内坐标按 oracle 的页面视口宽高折算）；断言 `cef_tree_open` 里 Shaders 1→0、`cef_input_frame_delta = 反映帧 − 注入帧` 在 0..2、`cef_forward_wheel` 增长。④ **性能**：`CallbackP95Microseconds ≤ 16667`（锚 = `windowless_frame_rate` 60 的帧间隔预算）；同时断言失败帧数为 0、`CpuPaintCount == 0`（加速共享纹理通路）。⑤ **两后端**：用例本身按 `--backend vulkan|d3d12` 各跑一次。⑥ **红态**（另起进程带 `CASCADED_CEF_GATE`）：`no-cef-init`（面板显式错误态 `E_CEF_GATE_NO_INIT`、帧数 0）、`no-vulkan-ext`（缺扩展时 `cef_external_memory=0`、帧数 0）、`snapshot-fallback`（`cef_fallback=1`、帧数 0）、`no-view-follow`（视图不跟随内容区，尺寸判据判红）—— 门控都必须让用例判红并点名对应错误码。另有 asset-browser-v2 的三条**资产页前端门控**（不用 `CASCADED_CEF_GATE`，用 `CASCADED_CEF_ASSET_GATE=off-selection|off-filter|off-modules`，值拼进资产页 URL 查询串 `?assetV2=<值>`，即 PROTOCOL.md §5 的握手测试字段，生产前端忽略）：off-selection 下同样单击读不到 `data-selected` ⇒ 选中断言红；off-filter 下输入串被忽略、可见仍 30 ⇒ 收窄断言红；off-modules 下 DOM 库子行 0 而 `asset_modules_*` 仍 16/16 ⇒ 库子行断言红。

`TestDockDropRetarget` 由 `dock-drop-retarget` 加入（**第 38 条，`--list` 最后一行；不进全量顺序跑**，按 `--test TestDockDropRetarget --backend d3d12 --headless 5` 单跑）：**原生停靠请求下一帧被处理**的时序回归。自建 1000×700 探针窗，用 `BeginFrameForTest/EndFrameForTest` 驱动与生产同名的 `Cascaded DockSpace` 与同构默认布局（editor-unity-layout 起的 Unity 风格：Hierarchy 左栏 / Inspector 右栏 / SceneView 中央 / 底部 Console + 资产浏览器同节点页签，dockspace 先于各窗提交——这是 ImGui 原生交付的提交顺序前提）；先断言初始布局里资产与 Console 同节点（生产形态），再把资产浏览器脱离节点成浮窗（`DockNode` 为空，与原生拖出后松手前的载荷同态），在 `BeginFrameForTest` 之后、当帧窗口提交之前调 `DockContextQueueDock`（7 参，实参=资产窗 + 当前 Console 节点）模拟原生入队；断言**当帧未并入**、**下一次 NewFrame 后**两窗节点 ID 相等（由 `GetWindowDockNodeId` 从 ImGui 状态读回，不取用例自报）。范围：只测「队列 → 下一帧 NewFrame 处理」的时序与帧循环顺序，不测交付门（原生 IsDelivery 的真实鼠标交付由交互验收覆盖）。**怎么把它弄红**：`CASCADED_DOCKDROP_SAME_FRAME_RED=1` 时同帧再手动调一次 `DockContextNewFrameUpdateDocking`（等价「请求当帧被处理」的时序破坏）⇒「当帧未并入」断言判红（`E_DOCKDROP_SAME_FRAME_MERGE`）。读数存档：`openspec/changes/dock-drop-retarget/evidence/2.1-*.txt`。

`dock-drop-retarget` 同时给壳读数加了四个键（`TestEditorImGuiShell` / `TestCefWebPanel` 的运行都会带上它们）：`shell_dock_node_asset` 与 `shell_dock_node_console`（两窗**当前** dock 节点 ID，由 C++ 侧 `GetWindowDockNodeId` 事后从 ImGui 状态读回、不取任何动作分支自报；原生页签合并后两值必须相等）、`cef_tab_visible`（C++ `ImGui::Begin` 的返回值经 `SceneViewRect.visible` 过界给 C#，由 `CefPanelHost` 写：并入节点但页签未选中时为 0，此时 `PumpInput` 不转发鼠标，CEF 帧泵照旧不停）、`cef_input_gate_selftest`（输入转发判定纯函数 `ShouldForwardPanelInput` 的三组字面期望，合法值 `0,1,0`）。缺键判红机制：`Main.cpp` 的 `TestEditorImGuiShell` 两处 `requireReadings(...)` 名单都含 `shell_dock_node_asset`/`shell_dock_node_console`（`cef_tab_visible` 在第二处名单里），editor-unity-layout 起还含 `shell_winrect_inspector`（两处）与 `shell_window_inspector`（两处），临时删掉任一键的写出即 `E_EDITORSHELL_READING_MISSING`；纯函数自检键 `cef_input_gate_selftest` 由同一个用例逐字断言 `0,1,0`（`E_EDITORSHELL_INPUT_GATE`）。拖回由 ImGui 原生停靠在下一帧完成并入，读数只记录结果（两窗节点 ID 相等、`cef_tab_visible=1`）。读数存档：`openspec/changes/dock-drop-retarget/evidence/1.2-*`、`3.1-*`。

（这份清单必须与 `GPUBackendTester.exe --list` 逐条一致，顺序也一致 —— 上面就是 `--list` 的实际顺序。全量运行的执行顺序略有不同：`TestCSharpConstantColor`、`TestCSharpStructuredBuffer` 与 `TestCSharpTextureSampling` 都排在 `TestGPUTiming` 之后、`TestCSharpWindowCallbacks` 之前，因为最后那条会显式关闭托管运行时、之后再没有测试能用 C#。`TestGPUTiming` 由 `vulkan-gpu-queries` 加入，覆盖一次图执行的逐 pass GPU 计时；`TestCSharpWindowCallbacks` 覆盖 10 类窗口/输入回调、替换/置空/重绑/关闭与借用窗口失效。`TestCSharpTriangle` 由 `csharp-render-backend-triangle` 加入（4.1 换面）：C# 经**原生直绑表面 + 糖层**用自己的顶点字节 / 着色器 / 窗口与离屏目标建图、提交并等待；C++ 侧从托管读数行 `[托管 读数]` 拿原生图对象地址，再从图附件的资源引用里取同一份离屏纹理做像素判据。`TestCSharpConstantColor` 由 `csharp-render-shader-constants` 加入：C# 用单 `POSITION` 顶点流 + `ConstantColor` 参数结构（3 个 `ColorSubStruct`）建图、两次 `SetPassParam` 绑定 `constantColorBlock`，原生侧读离屏目标做精确像素判据，并在同一次运行里由 C# 探针做两个**托管前置校验**负例（未知类型名 / 未登记着色器路径），C++ 侧按读数行 `negUnknown` / `negPath` 核对被拒；`skip-param` 的「后端执行次数 0」同样读自读数行。`TestCSharpStructuredBuffer` 由 `csharp-render-structured-buffer` 加入：C# 把图内登记的 1 元素结构化缓冲按名绑进 `StructuredColor` 参数结构、两次 `SetPassParam` 绑定 `structuredColorBlock`，原生侧读离屏目标做精确像素判据（背景 `(0,255,0,255)`、中心 `(255,0,255,255)`），并核对两个 pass 的缓冲字段解析名（读数行 `boundBuffer0/1` = `sbColors`）、缓冲元数据读数为只读 + 描述符数组长度 1、以及托管前置校验拒绝缓冲表外字段名（读数行 `negField`）。`TestCSharpTextureSampling` 由 `csharp-render-texture-sampling` 加入（**排在 `TestCSharpWindowCallbacks` 之前**，与另外两条 C# 用例同一理由）：C# 一次 `CreateTexture("texYellow2x2", 2, 2, 16 字节)` 完成创建 + 上传 + 转采样态，用位置 + 纹理坐标顶点流与 `TextureSampleBlock` 参数结构（`testTexture` / `testSampler`）两次 `SetPassParam` 绑定 `textureBlock`，原生侧读离屏目标做精确像素判据（背景 `(0,0,255,255)`、中心 `(255,255,0,255)`），并核对两个 pass 的纹理字段解析句柄（读数行 `texture` 与 `boundTexture0/1` 相等 ⇒ 与 `CreateTexture` 返回的是**同一对象**）、上传执行与提交执行分开计数、以及托管 disposed 摘要行。`TestIOErrorChannel` 由 `io-error-channel` 加入：批式读写六条失败路径各自打印一行读数、各自记判定（1.2 不存在的路径在 `Batch()` 抛 `ca_io::io_error`；1.3 越界读返回 `false` 且批内位置不推进；1.4① 排队读后删除源文件、1.4② 排队读后把源文件截短到 8 字节都必须在 `SubmitAndWait` 抛 `io_error`；1.5 写目标父目录不存在同样抛；5.1 经 `GetOrLoadResource` 加载不存在的资产路径抛 `io_error` 并点名该路径）。**怎么把它弄红**：把 `IOBatchImpl::Read` 的越界分支改回无条件接受 ⇒ 只有 1.3 那行判据不成立、整条用例判红；把 `SubmitAndWait` 的 `gcount()` 检查删掉 ⇒ 只有 1.4② 那行不成立。）

`TestCSharpScene` 由 `csharp-scene-foundation` 加入（**第 19 条，`--list` 里紧跟 `TestCSharpTriangle`，全量里必须排在 `TestCSharpWindowCallbacks` 之前**，同样依赖 C# 运行时）：C# 侧 `Scripting/Managed/Scene/SceneProbe.cs` 真跑四段——无活动场景零行为 → 序列化往返与失败通道 → 注册新场景并渲染 → 注销后从磁盘 `Load` 回来再注册 → 坏资源名——把结果打成 `[托管 读数] probe=scene-idle / scene-format / scene-state` 与 `[场景 断言]` 行；C++ 侧判读这些读数，并自己读回离屏捕获的像素（背景 `(0,0,255,255)`、中心 `(255,0,0,255)`）与**原生图**结构（场景 1 个 pass、2 个批次，宿主独立呈现 1 次，每批次一条 `POSITION(0)+COLOR(12)` 步长 24 顶点流、顶点数 6 = 两个三角形）。序列化断言：两实体往返 **54** 个字段 0 处不等（`rtChecked=54 rtMismatch=0`）、改一个 `Position` 分量后两份文件字节不同（`diffBytes=1`）、截断 / 版本 999 / 缺 id / 字段类型错 / 缺 `formatVersion` 各抛 `SceneFormatException` 且消息点名具体问题、`Save` 到不存在的目录抛 `IOException`（带路径）、坏资源名场景**能加载**（`badResLoad=ok`，Load 不查资源）而渲染期明确报错点名该着色器。生命周期断言：`OnStart` 首次注册调一次、重复注册同一场景不再调（`repeatDelta=0`）、`OnUpdate` 每帧递增且 `lastDtMicros` 逐帧等于引擎传入的 `deltaSeconds`（0.125 → 125000、0.25 → 250000）。**怎么把它弄红**：`CASCADED_CSHARP_SCENE_SELFTEST=skip-onupdate` ⇒ `E_SCENE_DT`；`=bad-color` ⇒ `E_SCENE_PIXEL`；把 Load 改成静默补默认值 ⇒ `trunc` / `version` / `missingId` 读数变成 `none`；静默跳过全部坏着色器会缺少本帧视口诊断。RA-07 起仅凭 `renderFrames` 不涨或旧探针重抛不能证明普通场景未提交。检查当帧 `Game viewport` 诊断、正常递增的 Tick、未改变的 LastError、`[viewport-submit]` 与 `[scene-native]` 逐图对应及后续恢复像素。两个旧探针都关闭时也须复现同一错误。窗口清屏呈现与暂存清屏分别记录，离屏只有清屏。`TestReferencedSceneMeshes` 还检查非首实体网格错误和混合着色器局部失败。历史读数存档：`openspec/changes/csharp-scene-foundation/evidence/`（`3.2-读数-vulkan.log` + 两张离屏捕获 PNG）。

`TestEditorWindowPanel` 由 editor-window-panel 加入（**第 18 条，全量里必须排在 `TestCSharpWindowCallbacks` 之前**，因为它依赖 C# 运行时）：测试自设 `CASCADED_EDITOR=1` 与专用端口 18391 起服务，覆盖 welcome/①set-title/②set-size/⑥单窗口三分区读数与计数增量/⑦撤销/⑧版本拒绝、③未知编号/④外部关窗失效/⑤线程边界/形状错与非法参数零原生调用，以及两层像素证据——⑨离屏捕获目标中心红、⑩窗口**真实 swapchain backbuffer 呈现前读回**视口中心精确 `(255,0,0,255)`、⑪改尺寸后捕获尺寸=新视口且仍红；收尾用 `CASCADED_EDITOR_STOP=1` 主动停服务（隔离后续用例）。**布局断言随 editor-asset-browser 的三分区更新**（2026-11-24 用户裁定底部通栏 dock）：就绪判据要两个控制器都绿（`controller/nav` + `dockController/dockNav`），启动断言面板/视口高 = 客户区高 − 240 且 dock 矩形 `(0, 客户区高−240, 客户区宽, 240)` 铺满底部，改尺寸后视口高 = 640 − 240 = 400、`set-size` 到 900x560 后捕获目标 = 580x320；**像素判据仍是中心精确 `(255,0,0,255)`（未放松），另加视口高显式断言补高度分辨力**。`CASCADED_EDITOR_SELFTEST=no-runtime` 变体验证运行时缺失时明确禁用不崩；`no-dock-controller` 变体验证第二控制器失败时同样明确禁用。

跑法：`GPUBackendTester.exe --backend vulkan|d3d12 --headless 10 --report <json>`；`--list` 列出可用测试；`--test <名字>` 只跑一个。每个测试各自写 `test_output/<名字>.log`，崩溃会写 `crash_YYYYMMDD_HHMMSS.dmp` 并在 stderr 打印异常名、异常码、崩溃模块。

### ③ 进程级脚本（`check_*.py` 前缀 14 个 + 助手 3 个）

`check_legacy_symbols.py`（旧符号守卫）、`check_hash_sources.py`（哈希来源盘点）、`check_bindable_audit.py`（可绑定面审计对账）、`check_binding_baseline.py`（绑定产物逐字节基线对账；当前基线 = `openspec/changes/archive/2026-11-11-csharp-bindings-namespace-alignment/evidence/基线产物哈希.txt`）、`check_native_snapshot.py`（真实头投影快照的独立清单对账）、`check_gpu_timing.py`（普通 `ExecuteGraph` 不得创建计时资源）、`check_window_system_bindings.py`（`GetMonitor` 与 10 类回调的 C++ / 托管两侧日志逐字段对拍）、`check_csharp_triangle.py`（C# 三角形的正常/负向像素报告对账）、`check_csharp_constant_color.py`（C# 常量色的正常/负向报告对账）、`check_csharp_structured_buffer.py`（C# 结构化缓冲的正常/负向报告对账）、`check_csharp_texture_sampling.py`（C# 纹理采样的正常/负向报告对账）、`check_csharp_host_failures.py`（宿主五条失败路径）、`check_csharp_host_readme.py`（`CSharpHost/README.md` 的 ABI 版本 / 接口编号表 / 探针开关 vs 代码真实值）、`verify_readme.py`（README 里的命令逐条重跑）、`read_dump.py`（读崩溃转储）、`spin_check.py`（轮界进度检查）。它们自己就是"进程级断言"的样板：跑别人的程序，只看**退出码 + 输出里的可核子串**。

`check_csharp_constant_color.py` 的判据（`csharp-render-shader-constants` 任务 4.1）：报告目录里必须有 `csharp_constant_color_<backend>_<mode>.json` 六份（两个后端 × normal / bad-struct-colors / skip-param）。正常模式要求 `status = pass` 且同次 PNG `TestCSharpConstantColor_<backend>_normal.png` 非空；`bad-struct-colors` 要求 `status = fail` 且 `error` 含 `E_CONSTCOLOR_PIXEL`；`skip-param` 要求 `status = fail`、`error` 含 `E_CONSTCOLOR_PARAM` **并且**含「后端执行次数 0」（判据是提交前拒绝，不读像素 —— 未定义内容的像素不能当判据）。缺报告、正常不是 pass、负向被错误接受、skip-param 没有执行次数读数都非零；报告目录不存在按"判据自身失效"退出 2。红态构造：不跑任何常量色测试直接运行它 ⇒ 六份报告全缺、退出 1（见 `openspec/changes/archive/2026-11-04-csharp-render-shader-constants/evidence/host-pixel-red.log`）；把某份 `skip-param` 报告改成 `pass` ⇒ "负向结果被错误接受"。

`check_csharp_structured_buffer.py` 的判据（`csharp-render-structured-buffer` 任务 4.1）：报告目录里必须有 `csharp_structured_buffer_<backend>_<mode>.json` 八份（两个后端 × normal / bad-buffer-color / unbound-field / bad-buffer-name）。正常模式要求 `status = pass` 且同次 PNG `TestCSharpStructuredBuffer_<backend>_normal.png` 非空；`bad-buffer-color` 要求 `status = fail`、`error` 含 `E_SB_PIXEL` **并且**含 `(0,0,255,255)`（判据是中心像素精确等于它，不是"非 magenta"这种空帧也能过的弱判据）；`unbound-field` 与 `bad-buffer-name` 要求 `status = fail`、`error` 含 `E_SB_BIND`、含「后端执行次数 0」与对应名字（`colorStructuredBuffer` / `sbColorsMissing`），两者都**不读像素**（提交前拒绝，未定义内容的像素不能当判据）。缺报告、正常不是 pass、负向被错误接受、错误码或读数不对都非零；报告目录不存在按"判据自身失效"退出 2。红态构造：不跑任何结构化缓冲测试直接运行它 ⇒ 八份报告全缺、退出 1（见 `openspec/changes/archive/2026-11-04-csharp-render-structured-buffer/evidence/host-pixel-red.log`）；把某份 `unbound-field` 报告改成 `pass` ⇒ "负向结果被错误接受"（自检读数见 `openspec/changes/archive/2026-11-04-csharp-render-structured-buffer/evidence/pixel-validation.log` 的 F 节）。

`check_csharp_texture_sampling.py` 的判据（`csharp-render-texture-sampling` 任务 1.2 / 4.1）：报告目录里必须有 `csharp_texture_sampling_<backend>_<mode>.json` 八份（两个后端 × normal / bad-texture-color / unbound-image / unbound-sampler）。两种像素模式（`normal` 与 `bad-texture-color`）要求同次 PNG `TestCSharpTextureSampling_<backend>_<mode>.png` 非空：`normal` 要求 `status = pass`；`bad-texture-color` 要求 `status = fail`、`error` 含 `E_TEX_PIXEL` **并且**含 `(0,255,255,255)`（判据是中心像素精确跟着纹理字节变，证明"字节 → 纹理 → 采样 → 像素"整链参与）。`unbound-image` 与 `unbound-sampler` 要求 `status = fail`、`error` 含 `E_TEX_BIND`、点名 `testTexture` / `testSampler`、含「本次提交执行增量 0」与「上传执行 1」（上传那一次是单列计数、不计入提交判据），两者都**不读像素**。缺报告、正常不是 pass、负向被错误接受、错误码或读数不对都非零；报告目录不存在按"判据自身失效"退出 2。红态构造：不跑任何纹理测试直接运行它 ⇒ 八份报告全缺、退出 1；报告目录不存在 ⇒ 退出 2（两态读数见 `openspec/changes/archive/2026-11-04-csharp-render-texture-sampling/evidence/tex-test-skeleton.log`）。

`check_csharp_host_readme.py` 的判据（`csharp-render-shader-constants` 任务 4.2；`csharp-render-texture-sampling` 任务 3.1 扩到 README 全文；`render-interface-merge` 任务 4.1 把真值来源换成生成产物）：`CSharpHost/README.md` 的 ABI 版本、函数表字节数、接口编号表与探针开关清单，逐项对拍生成产物 —— `codegen/bindings/BindingRegistry.Bindings.h` 的 `kEngineApiVersion`、`static_assert(sizeof(EngineApi) == N)`、`kBindingInterfaceId*` 编号常量，以及生成 `EngineApi.Bindings.cs` 的编号常量；另外逐行扫描 README **全文**的「函数表 N 字节」「ABI vN」「`sizeof(EngineApi) == N`」「托管侧期望 N」「不是 N」读数，任一处与真实值不符都点名行号与原文。生成产物缺失或读不到关键常量 ⇒ 按"判据自身失效"退出 2（不跳过）。红态构造：把 README 的 `**v9**` 改成 `v8` ⇒ 退出码 1 并点名「ABI 版本不符：README 写 v8、生成 kEngineApiVersion=9」；把编号表某行的接口名改掉 ⇒ 退出码 1 并点名编号与两侧名字。

`check_csharp_triangle.py` 的判据（`csharp-render-backend-triangle` 任务 4.1）：报告目录里必须有 `csharp_triangle_<backend>_<mode>.json` 十份（两个后端 × normal / skip-draw / bad-vertex / skip-present / skip-wait）。正常模式要求 `status = pass` 且同次 PNG 非空；四个负向模式要求 `status = fail` 且 `error` 里的错误码对得上（skip-draw → `E_TRIANGLE_DRAW`、bad-vertex → `E_TRIANGLE_PIXEL`、skip-present → `E_TRIANGLE_PRESENT`、skip-wait → `E_TRIANGLE_WAIT`）。缺报告、正常不是 pass、负向被错误接受都非零；报告目录本身不存在按"判据自身失效"退出 2。红态构造：不跑任何像素测试直接运行它 ⇒ 十份报告全缺、退出 1（见 `openspec/changes/archive/2026-11-03-csharp-render-backend-triangle/evidence/host-pixel-red.log`）；把某份 skip-draw 报告改成 `pass` ⇒ "负向结果被错误接受"。

`check_gpu_timing.py` 的判据（`vulkan-gpu-queries` 任务 5.1，design D6）：读出两个后端源文件、剥注释、按花括号配平取出 `void <类>::ExecuteGraph(` 的函数体，函数体里不得出现 `ExecuteGraphTimed` / `GetTimingCapabilities` / `D3D12GPUTiming` / `VulkanGPUTiming` / `CreateQueryHeap` / `createQueryPool` / `SetTimingRecorder`。退出码 0 = 两个后端都干净、1 = 有违反、2 = 判据自身失效（找不到文件/函数体，或函数体里没有 `CompileAndExecute`）。红态构造：在 D3D12 的普通 `ExecuteGraph` 里插一句 `(void)GetTimingCapabilities(EGPUQueueType::eDirect);` ⇒ 退出码 1 并点名该符号；删掉后回到 0。

**绑定发射器的判据在另一个目录，但已经接进构建**：`Tools/CodeGen/check_bindings.py` 做这些事 —— 期望签名逐行对拍、C++/C# **两层对齐**（native 字段层 + 托管表面层）、**结构桩判据**（剥注释后看 thunk 有没有真调实现；真实接口桩数必须 0、夹具只打印）、**覆盖率下限**（thunk 数必须等于期望文件里的独立清单）、**托管表面判据**（`public` 类型里不许出现 `delegate*` / `void*` / `ulong`，表面成员数必须等于「接口头里的纯虚方法数 − `CA_BIND_SKIP` 数」）、**第二张矩阵的六行 conformance**、**共享公开值类型判据**（`RenderDesc` / `RenderNested` / 枚举等文件的内容、`bool` 的 `I1` 声明、`[Flags]`、`// 限定名：` 唯一性，以及"共享文件不许混进函数表/异常类"；`GPUBufferDescriptor` 的两个 `uint64_t` 字段按 `ulong` 允许，其余共享记录仍禁 `ulong`）、**渲染基础公开表面签名**（`IBindFoundation` 的记录 / 枚举 / `byte[]` / `IntPtr` 整条签名）、**夹具识别**（`BindableShapes.Render*.h` 必须仍被 `BindableShapes*.h` 规则收进夹具集合）、**登记表判据**（`render-interface-merge` 任务 1.3/2.1：编号 → 接口完整限定名逐项对账、主表必须 1..N 连续 / 夹具表 8..M 连续、`EngineApi` 两侧各 12 个字段逐字声明、`kEngineApiVersion = 13`、`static_assert(sizeof(EngineApi) == 80u`、C# 编号常量与绑定清单条目数（ABI v13，新增 64 位绑定指纹））。它由 `build.py` 在绑定生成之后调用并传 `--product-dir`，非零退出直接让构建失败，stdout 逐行转发（所以"夹具桩数"那行每次构建都看得见）。行为断言落在 `Test/CoreTests/`（第 ① 层）：`BindingsGetApiTest.cpp`（取表握手）、`BindingsHandleTest.cpp`（强/弱/借用三类句柄、代际回绕、并发、1002 的触发与清零反例）、`BindingsWeakHandleTest.cpp`（弱引用不抬高计数、对象析构后 1001）、`WindowBindingsCompileTest.cpp`（`IWindow` 产物编译 + 借用句柄 + 句柄发行者 + 1001）、`BindingsCallbackTest.cpp`（函数指针 + 用户令牌的原生回调：参数顺序、替换、旧注册号注销、空指针、重入 1004、异常 1003 与原文）、`BindingsNestedLayoutTest.cpp`（递归纯标量记录的布局/按值搬运/defaulted 比较运算符 + 非法嵌套成员非零退出并点名路径）、`BindingsCrossInterfaceTest.cpp`（跨头文件目标入口、发行者与目标两类角色、配对释放、无见证 / 过期见证借用、`shared_ptr` 入参重建）、`BindingsRenderFoundationTest.cpp`（公开记录 / 枚举 / 标志位 / 包装值 / 字节混合参数的原生读数、空指针配非零长度在 thunk 入口拒绝，以及 8 个 `BindableShapes.RenderReject*.h` 的生成期拒绝探针）、`BindingsNativeShapesTest.cpp`（原生形态：非纯虚/非虚采集、自返回、静态工厂返回纯标量记录、Create、重载序数槽、资源引用值类、序列化块往返与五例畸形块、参数注入，以及六条生成期拒绝探针）、`BindingsNativeSurfaceTest.cpp`（原生五类表面：工厂槽、句柄往返、`WindowHandle` 三方法、标量容器两段式，以及值类第二条对象通道 —— `Present(WindowHandle 构造的引用)` 错误码 0 / 呈现项 1）。

**托管表面这一层由谁把守**（`csharp-window-creation` 任务 5.2/5.6/5.7，三条互相独立的判据）：

| 判据 | 位置 | 它抓的是 |
|---|---|---|
| `check_surface()` | `check_bindings.py`，每次构建都跑 | 表面类型在不在、名字是不是逐字照抄、`public` 类型里有没有 native 细节（`delegate*`/`void*`/`ulong`）、表面成员数对不对（期望数从**接口头**算，不从产物读） |
| `check_surface_matrix()` | 同上 | 第二张矩阵六行各自的**整条签名**（`public bool GetFlag()` 之类）—— 只比名字抓不住 `bool`→`int` |
| `SurfaceSignatureCheck.cs` | `Scripting/Managed/`，编进 `Scripting.Managed` | 61 行含 `Func<>` / `Action<>` 的签名断言（口径：`git grep -c 'Func<\|Action<' -- Scripting/Managed/SurfaceSignatureCheck.cs`，2026-11-05 实测仍为 61；**该文件本身没有计数断言**，61 只是仓库级观测口径）：签名映射错就是**编译错误**；`VerifyValueTypes` 另行按真实 CLR 布局核对公开记录与枚举（含 `TextureSamplerDescriptor` 的大小 / 偏移与三个枚举底层类型） |

`check_error_codes()` 另管错误码：产物里的 `<线形>_ERROR_*` 常量与所有 `_setError` 的码逐个对 `Tools/CodeGen/CodeGenMain.cpp` 的 `kBindErrorCodes`（1001–1010，全部具名），裸字面量直接红；`Tools/CodeGen/README.md` 的错误码表与 `check_bindings.py` 的 `ERROR_CODE_TABLE` 必须与它同源。`Tools/check_window_system_bindings.py --log <test_output/...log> [--callbacks]` 是另一条独立的第 ③ 层判据：`GetMonitor` 的两个矩形 + DPI、无效显示器编号的 1006、10 类回调的窗口身份与全部标量参数都从**同一次测试进程写出的日志**里逐项比对，缺一项或数值不符即非零。

**跨边界端到端落在第 ② 层**：`Test/GPUBackendTester` 的 `TestCSharpWindow` 与 `TestCSharpWindowCallbacks` 是把「C++ → 托管表面 → 引擎侧对账」走通的两条用例。`TestCSharpWindow` 用真实窗口系统：C++ 侧建窗、登记两个实例（编号 1 = `IWindow`、编号 2 = `IWindowSystem`，实例名见 `CSharpHost/README.md`）、泵一帧显示器列表，托管侧读尺寸/关闭标志/计数/`GetMonitor`（两个矩形 + DPI）并验证无效显示器编号抛 1006；`Tools/check_window_system_bindings.py` 对拍两侧日志。`TestCSharpWindowCallbacks` 用固定夹具走 10 类回调与生命周期（替换、置空、重绑、关闭、借用窗口失效、重入 1004、跨线程 1005、异常 1003），并在最后显式调用 `IScriptHost::Shutdown` 验证关闭前先执行托管注销；脚本加 `--callbacks` 逐类对拍窗口身份与全部标量参数。跑法：`GPUBackendTester.exe --backend vulkan --test <名字> --headless 30`，读数在 `test_output/<名字>.log`，判定在 `test_output/result.json` 的 `status`；进程退出码同样反映红绿（0 = 全部 pass，1 = 至少一条 fail），但**判定以 `status` 为准**。

## C#Host 的测试怎么做（本规范的第一份应用样板）

**已实现（2026-10-18，`csharp-hostfxr-bootstrap` 的 5.1–5.3）**：下面两层都在跑，红态都构造过。实测读数：

```
② 层：out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --headless 2 --report tmp\v.json
       → 9/9 pass（含 TestScriptHost）
     红态：把 Host.cs 里 Tick 的 return s_tickCount; 改成 return 0; → pass=8 / fail=1，唯一的 fail 就是 TestScriptHost

③ 层：python Tools\check_csharp_host_failures.py
       → 5 个场景：5 通过、0 失败（退出码 0）
     红态：把场景 1 的期望退出码临时改成 4 → [失败] 缺托管程序集…、4 通过、1 失败（退出码 1）
```

`CSharpHost` 有两类行为要测，正好各落一层：

### 层 ②：`TestScriptHost`（加它的时候是第 9 条；当前清单一共 38 条，其中 `TestEditorAssetBrowser` / `TestWebRenderSpike` / `TestSourceImporters` / `TestCodeSourceDisplay` / `TestUnifiedContentModel` / `TestImGuiBinding` / `TestImGuiDockingFrame` / `TestImGuiDockingLayout` / `TestImGuiSceneViewSpike` / `TestImGuiDockingSceneView` / `TestImGuiMultiViewport` / `TestImGuiWebViewPanel` / `TestImGuiAssetBrowser` / `TestEditorImGuiShell` / `TestCefWebPanel` / `TestDockDropRetarget` 独立进程跑，全量同进程顺序跑 22 条）

测"运行时起来了且双向可调"，断言全部来自进程内状态：

```
GetInstance<cs_script::IScriptHost>() 非空
  → IsAvailable() == true
  → LastError() 是空串
  → Tick(0.016) == 1         // 托管侧回的是"第几次 Tick"
  → Tick(0.016) == 2         // 递增，证明状态在托管侧真的保留了
  → LastError() 仍是空串
```

- **为什么在 ②层**：它需要模块加载与真实运行时；①层不开模块。
- **怎么弄红**：在 `Host.cs` 里把 `Tick` 的 `return s_tickCount;` 改成 `return 0;` ⇒ 只有这一条红、其余 8 条仍绿（证明它真在断言，而不是跟着别人一起绿）。
- **注意区分**：`Scripting.Managed.dll` 缺失属于"宿主级前置失败"（进程退出码 3、整批红），不是本条的断言失败 —— 这种情形交给下面 ③层的脚本断言退出码。

### 层 ③：`Tools/check_csharp_host_failures.py`

测"五条失败路径都响"，每条都是**启动即失败**，只能从进程外面断言：

| 场景 | 怎么制造（用运行时开关，不改源码） | 断言 |
|---|---|---|
| 缺托管程序集 | 把 `bin\Scripting.Managed.dll` 临时改名 | 退出码 **3** 且输出含 `Scripting.Managed.dll` 与 `找过的路径` |
| 配置路径不存在 | `CASCADED_CSHARP_RUNTIMECONFIG=<tmp\ 里不存在的路径>` | 退出码 **3** 且输出含该路径与 `hostfxr.dll` |
| 要的运行时版本本机没有 | `CASCADED_CSHARP_RUNTIMECONFIG` 指向一份 `"version":"7.0.0"` 的副本 | 退出码 **3** 且输出含 `7.0.0` 与 `本机已装的运行时版本` |
| 函数表 ABI 不符 | `CASCADED_CSHARP_SELFTEST=abi-mismatch`（引擎侧把当前 v10 加成 11） | 退出码 **3** 且输出含 `ABI 版本不符` 与 `托管侧期望 10`（点名当前 ABI，不再期待旧版本 2 / 6 / 7 / 8 / 9） |
| 托管方法抛异常 | `CASCADED_CSHARP_SELFTEST=throw`（托管侧 `Tick` 抛一次） | 退出码 **1**（受控失败：`GPUBackendTester` 对失败的当前操作按既有约定返回 1）、输出含 `Tick 抛异常` 与错误码 **4**、且**不产生**新 `crash_*.dmp` |

- **运行时自检开关是这条测试能自动化的前提**：CSharpHost 与托管侧的自检开关（`abi-mismatch`、`throw`、`layout-mismatch`、`monitor-mismatch`、`monitor-skip-invalid`、`CASCADED_CSHARP_CALLBACK_PROBE` / `CASCADED_CSHARP_CALLBACK_PHASE`）让红态不必临时改源码；开关只在 Debug 下生效，并在 `CSharpHost/README.md` 里登记。
- **脚本结构**：`for each 场景 → 造环境 → 跑 tester（--headless 1）→ 断言退出码与子串 → finally 还原`；退出码 `0/1/2` 同第 5 条约定。
- **跑一次要多久**：每个场景一次 headless 启动（实测 1~2 秒），五条加起来 10 秒量级，可以放进"改完必须跑"的那一组。

### 两层的关系

②层管"**正常能跑通**"，③层管"**坏的时候会响**"。两层都绿才算 C#Host 有测试；只做 ②层会漏掉全部失败路径，只做 ③层会漏掉"Tick 回值其实错了"这类静默错误。

## 改完代码必须跑的最小集合

```powershell
python build.py --config Debug
out\build\x64-debug\bin\CoreTests.exe
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --headless 10 --report tmp\v.json
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --headless 10 --report tmp\d.json
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestGPUTiming --headless 10
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestGPUTiming --headless 10
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpWindow --headless 2
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpWindowCallbacks --headless 2
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestEditorWindowPanel --headless 10
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestEditorWindowPanel --headless 10
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestEditorAssetBrowser --headless 10
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestEditorAssetBrowser --headless 10
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestEditorImGuiShell --headless 10
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestEditorImGuiShell --headless 10
# cef-realtime-web-panel 4.1/4.2：CEF 实时面板（两后端）+ 四门控各自必须判红并点名错误码
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCefWebPanel --headless 10
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCefWebPanel --headless 10
$env:CASCADED_CEF_GATE='no-cef-init'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCefWebPanel --headless 10; Remove-Item Env:\CASCADED_CEF_GATE
$env:CASCADED_CEF_GATE='no-vulkan-ext'; out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCefWebPanel --headless 10; Remove-Item Env:\CASCADED_CEF_GATE
$env:CASCADED_CEF_GATE='snapshot-fallback'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCefWebPanel --headless 10; Remove-Item Env:\CASCADED_CEF_GATE
$env:CASCADED_CEF_GATE='no-view-follow'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCefWebPanel --headless 10; Remove-Item Env:\CASCADED_CEF_GATE
# asset-browser-v2 3.1：资产页前端门控（值拼进 URL ?assetV2=...）—— 三条都必须在各自断言处判红
$env:CASCADED_CEF_ASSET_GATE='off-selection'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCefWebPanel --headless 10; Remove-Item Env:\CASCADED_CEF_ASSET_GATE
$env:CASCADED_CEF_ASSET_GATE='off-filter'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCefWebPanel --headless 10; Remove-Item Env:\CASCADED_CEF_ASSET_GATE
$env:CASCADED_CEF_ASSET_GATE='off-modules'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCefWebPanel --headless 10; Remove-Item Env:\CASCADED_CEF_ASSET_GATE
# editor-imgui-shell 1.1 的负控 / 红态：负控必须通过（UI 未设 ⇒ 无 shell_* 读数），红态必须失败并点名 E_EDITORSHELL_NO_ONFRAME
$env:CASCADED_EDITOR_SHELL_SELFTEST='no-ui'; out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestEditorImGuiShell --headless 10; Remove-Item Env:\CASCADED_EDITOR_SHELL_SELFTEST
$env:CASCADED_EDITOR_SHELL_SELFTEST='no-frame-host'; out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestEditorImGuiShell --headless 10; Remove-Item Env:\CASCADED_EDITOR_SHELL_SELFTEST
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestWebRenderSpike --headless 10
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestWebRenderSpike --headless 10
# 红态（四个开关）把上面两条 TestWebRenderSpike 各自加上 `$env:CASCADED_EDITOR_SPIKE_SELFTEST='<开关>'` 即可；
# D3D12 与 Vulkan 各跑一遍（开关/判据/失败码与后端无关）。
$env:CASCADED_EDITOR_SPIKE_SELFTEST='skip-native-render'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestWebRenderSpike --headless 10; Remove-Item Env:\CASCADED_EDITOR_SPIKE_SELFTEST
$env:CASCADED_EDITOR_SPIKE_SELFTEST='hide-canvas'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestWebRenderSpike --headless 10; Remove-Item Env:\CASCADED_EDITOR_SPIKE_SELFTEST
$env:CASCADED_EDITOR_SPIKE_SELFTEST='local-red'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestWebRenderSpike --headless 10; Remove-Item Env:\CASCADED_EDITOR_SPIKE_SELFTEST
$env:CASCADED_EDITOR_SPIKE_SELFTEST='no-line'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestWebRenderSpike --headless 10; Remove-Item Env:\CASCADED_EDITOR_SPIKE_SELFTEST
$env:CASCADED_EDITOR_SELFTEST='no-runtime'; out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestEditorWindowPanel --headless 10; Remove-Item Env:\CASCADED_EDITOR_SELFTEST
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpScene --headless 10 --report tmp\scene_v.json
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpScene --headless 10 --report tmp\scene_d.json
$env:CASCADED_CSHARP_SCENE_SELFTEST='skip-onupdate'; out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpScene --headless 10 --report tmp\scene_red_dt.json; Remove-Item Env:\CASCADED_CSHARP_SCENE_SELFTEST
$env:CASCADED_CSHARP_SCENE_SELFTEST='bad-color'; out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpScene --headless 10 --report tmp\scene_red_pixel.json; Remove-Item Env:\CASCADED_CSHARP_SCENE_SELFTEST
python Tools\check_window_system_bindings.py --log test_output\TestCSharpWindow.log
python Tools\check_window_system_bindings.py --log test_output\TestCSharpWindowCallbacks.log --callbacks
python Tools\check_gpu_timing.py
python Tools\CodeGen\check_bindable_audit.py
python Tools\CodeGen\check_bindings.py --product-dir out\build\x64-debug\codegen\bindings
python Tools\check_csharp_constant_color.py
python Tools\check_csharp_structured_buffer.py
python Tools\check_csharp_host_readme.py
python Tools\CodeGen\verify_readme.py
```

C# 三角形的像素判据（`csharp-render-backend-triangle`）另外要跑十次：两个后端 × 正常与四个 Debug 自检模式，报告路径按 `test_output\csharp_triangle_<backend>_<mode>.json` 命名，最后 `python Tools\check_csharp_triangle.py` 对账（缺一份即非零）：

```powershell
# normal（不设模式变量）
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpTriangle --headless 10 --report test_output\csharp_triangle_d3d12_normal.json
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpTriangle --headless 10 --report test_output\csharp_triangle_vulkan_normal.json
# 四个负向模式（每个后端各一次，共 8 份）
$env:CASCADED_CSHARP_RENDER_SELFTEST='skip-draw';    out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpTriangle --headless 10 --report test_output\csharp_triangle_d3d12_skip-draw.json
$env:CASCADED_CSHARP_RENDER_SELFTEST='bad-vertex';   out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpTriangle --headless 10 --report test_output\csharp_triangle_d3d12_bad-vertex.json
$env:CASCADED_CSHARP_RENDER_SELFTEST='skip-present'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpTriangle --headless 10 --report test_output\csharp_triangle_d3d12_skip-present.json
$env:CASCADED_CSHARP_RENDER_SELFTEST='skip-wait';    out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpTriangle --headless 10 --report test_output\csharp_triangle_d3d12_skip-wait.json
$env:CASCADED_CSHARP_RENDER_SELFTEST='skip-draw';    out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpTriangle --headless 10 --report test_output\csharp_triangle_vulkan_skip-draw.json
$env:CASCADED_CSHARP_RENDER_SELFTEST='bad-vertex';   out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpTriangle --headless 10 --report test_output\csharp_triangle_vulkan_bad-vertex.json
$env:CASCADED_CSHARP_RENDER_SELFTEST='skip-present'; out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpTriangle --headless 10 --report test_output\csharp_triangle_vulkan_skip-present.json
$env:CASCADED_CSHARP_RENDER_SELFTEST='skip-wait';    out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpTriangle --headless 10 --report test_output\csharp_triangle_vulkan_skip-wait.json
Remove-Item Env:\CASCADED_CSHARP_RENDER_SELFTEST
python Tools\check_csharp_triangle.py
```

C# 常量色（着色器参数）的像素判据（`csharp-render-shader-constants`）另外要跑六次：两个后端 × 正常与两个 Debug 自检模式，报告路径按 `test_output\csharp_constant_color_<backend>_<mode>.json` 命名，最后 `python Tools\check_csharp_constant_color.py` 对账（缺一份即非零）：

```powershell
# normal（不设模式变量）
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpConstantColor --headless 10 --report test_output\csharp_constant_color_d3d12_normal.json
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpConstantColor --headless 10 --report test_output\csharp_constant_color_vulkan_normal.json
# 两个负向模式（每个后端各一次，共 4 份）
$env:CASCADED_CSHARP_CONSTCOLOR_SELFTEST='bad-struct-colors'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpConstantColor --headless 10 --report test_output\csharp_constant_color_d3d12_bad-struct-colors.json
$env:CASCADED_CSHARP_CONSTCOLOR_SELFTEST='skip-param';        out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpConstantColor --headless 10 --report test_output\csharp_constant_color_d3d12_skip-param.json
$env:CASCADED_CSHARP_CONSTCOLOR_SELFTEST='bad-struct-colors'; out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpConstantColor --headless 10 --report test_output\csharp_constant_color_vulkan_bad-struct-colors.json
$env:CASCADED_CSHARP_CONSTCOLOR_SELFTEST='skip-param';        out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpConstantColor --headless 10 --report test_output\csharp_constant_color_vulkan_skip-param.json
Remove-Item Env:\CASCADED_CSHARP_CONSTCOLOR_SELFTEST
python Tools\check_csharp_constant_color.py
```

C# 结构化缓冲的像素与提交前拒绝判据（`csharp-render-structured-buffer`）另外要跑八次：两个后端 × 正常与三个 Debug 自检模式，报告路径按 `test_output\csharp_structured_buffer_<backend>_<mode>.json` 命名，最后 `python Tools\check_csharp_structured_buffer.py` 对账（缺一份即非零）：

```powershell
# normal（不设模式变量）
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpStructuredBuffer --headless 10 --report test_output\csharp_structured_buffer_d3d12_normal.json
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpStructuredBuffer --headless 10 --report test_output\csharp_structured_buffer_vulkan_normal.json
# 三个负向模式（每个后端各一次，共 6 份）
$env:CASCADED_CSHARP_SB_SELFTEST='bad-buffer-color'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpStructuredBuffer --headless 10 --report test_output\csharp_structured_buffer_d3d12_bad-buffer-color.json
$env:CASCADED_CSHARP_SB_SELFTEST='unbound-field';    out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpStructuredBuffer --headless 10 --report test_output\csharp_structured_buffer_d3d12_unbound-field.json
$env:CASCADED_CSHARP_SB_SELFTEST='bad-buffer-name';  out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpStructuredBuffer --headless 10 --report test_output\csharp_structured_buffer_d3d12_bad-buffer-name.json
$env:CASCADED_CSHARP_SB_SELFTEST='bad-buffer-color'; out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpStructuredBuffer --headless 10 --report test_output\csharp_structured_buffer_vulkan_bad-buffer-color.json
$env:CASCADED_CSHARP_SB_SELFTEST='unbound-field';    out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpStructuredBuffer --headless 10 --report test_output\csharp_structured_buffer_vulkan_unbound-field.json
$env:CASCADED_CSHARP_SB_SELFTEST='bad-buffer-name';  out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpStructuredBuffer --headless 10 --report test_output\csharp_structured_buffer_vulkan_bad-buffer-name.json
Remove-Item Env:\CASCADED_CSHARP_SB_SELFTEST
python Tools\check_csharp_structured_buffer.py
```

C# 纹理采样的像素与提交前拒绝判据（`csharp-render-texture-sampling`）另外要跑八次：两个后端 × 正常与三个 Debug 自检模式，报告路径按 `test_output\csharp_texture_sampling_<backend>_<mode>.json` 命名，最后 `python Tools\check_csharp_texture_sampling.py` 对账（缺一份即非零）：

```powershell
# normal（不设模式变量）
out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpTextureSampling --headless 10 --report test_output\csharp_texture_sampling_d3d12_normal.json
out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpTextureSampling --headless 10 --report test_output\csharp_texture_sampling_vulkan_normal.json
# 三个负向模式（每个后端各一次，共 6 份）
$env:CASCADED_CSHARP_TEX_SELFTEST='bad-texture-color'; out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpTextureSampling --headless 10 --report test_output\csharp_texture_sampling_d3d12_bad-texture-color.json
$env:CASCADED_CSHARP_TEX_SELFTEST='unbound-image';     out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpTextureSampling --headless 10 --report test_output\csharp_texture_sampling_d3d12_unbound-image.json
$env:CASCADED_CSHARP_TEX_SELFTEST='unbound-sampler';   out\build\x64-debug\bin\GPUBackendTester.exe --backend d3d12 --test TestCSharpTextureSampling --headless 10 --report test_output\csharp_texture_sampling_d3d12_unbound-sampler.json
$env:CASCADED_CSHARP_TEX_SELFTEST='bad-texture-color'; out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpTextureSampling --headless 10 --report test_output\csharp_texture_sampling_vulkan_bad-texture-color.json
$env:CASCADED_CSHARP_TEX_SELFTEST='unbound-image';     out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpTextureSampling --headless 10 --report test_output\csharp_texture_sampling_vulkan_unbound-image.json
$env:CASCADED_CSHARP_TEX_SELFTEST='unbound-sampler';   out\build\x64-debug\bin\GPUBackendTester.exe --backend vulkan --test TestCSharpTextureSampling --headless 10 --report test_output\csharp_texture_sampling_vulkan_unbound-sampler.json
Remove-Item Env:\CASCADED_CSHARP_TEX_SELFTEST
python Tools\check_csharp_texture_sampling.py
```

判定：CoreTests 退出码 0 且 `PASSED` 27 行；两份全量 report 里 22 条 `status` 全为 `pass`（全量同进程顺序跑 22 条；**第 23 条 `TestEditorAssetBrowser` 两后端各一次独立进程跑，第 24 条 `TestWebRenderSpike` 也两后端各一次独立进程跑**，都不进全量 report）；两条 `TestGPUTiming` 与两条 `TestCSharpWindow*` 命令退出码 0；两条 `TestCSharpImporter`（Vulkan / D3D12）`status` 为 `pass`，且日志里的导入器级字节哈希与 `evidence/2.2-改前字节.txt` 逐字相同；`check_window_system_bindings.py` 两份日志都 0；`check_gpu_timing.py`、`check_bindable_audit.py`、`check_bindings.py`、`verify_readme.py`、`check_csharp_host_readme.py` 退出码 0；十份 `csharp_triangle_*` report 里正常两份 `pass`、负向八份 `fail` 且错误码对得上（skip-draw 是 `E_TRIANGLE_DRAW`），`check_csharp_triangle.py` 退出码 0；六份 `csharp_constant_color_*` report 里正常两份 `pass`、`bad-struct-colors` 两份 `fail` 且错误码 `E_CONSTCOLOR_PIXEL`、`skip-param` 两份 `fail` 且错误码 `E_CONSTCOLOR_PARAM` 并带「后端执行次数 0」，`check_csharp_constant_color.py` 退出码 0；八份 `csharp_structured_buffer_*` report 里正常两份 `pass`、`bad-buffer-color` 两份 `fail` 且错误码 `E_SB_PIXEL` 并带中心 `(0,0,255,255)`、`unbound-field` 两份与 `bad-buffer-name` 两份 `fail` 且错误码 `E_SB_BIND` 并带「后端执行次数 0」，`check_csharp_structured_buffer.py` 退出码 0；八份 `csharp_texture_sampling_*` report 里正常两份 `pass`、`bad-texture-color` 两份 `fail` 且错误码 `E_TEX_PIXEL` 并带中心 `(0,255,255,255)`、`unbound-image` 两份与 `unbound-sampler` 两份 `fail` 且错误码 `E_TEX_BIND` 并带「本次提交执行增量 0」与「上传执行 1」，`check_csharp_texture_sampling.py` 退出码 0；两条 `TestCSharpScene` 绿跑 `status = pass`、两档场景红态 `status = fail` 且错误码对得上（`skip-onupdate` → `E_SCENE_DT`、`bad-color` → `E_SCENE_PIXEL`）。新增/改动 C#Host 时再加 `TestScriptHost` 与 `Tools\check_csharp_host_failures.py`（ABI 期望版本随当前生成常量走，当前 v9）。

## C# 脚本层与 `--show-window-seconds`

`Scripting/Managed/UserScript.cs` 是**用户可写的脚本**：宿主 `Host.cs` 在**编号 1、2 两张函数表都绑定成功之后**调用它一次（整个进程只调一次），使用者改这个文件重新构建即生效，不必碰 `Host.cs`。脚本里建的窗口是弱持有：不 `CloseWindow()` 就一直活到进程退出（`Dispose` 只释放句柄）。

`GPUBackendTester` 的 `--show-window-seconds <N>`：所有选中的测试跑完之后，进程再保持 N 秒，每轮 `Tick()` + `UpdateSystem()`，用来让窗口留在屏幕上给人看见/截图。**没有默认值**：不传就不进这段循环；`N` 必须是正整数（`0` / 负数 / 非数字 / 溢出都非零退出并在 stderr 说明用法）。判据落在 `test_output/keep_window.log`：`保持窗口判据：通过/失败（循环 … 次 / Tick 调用 … 次 / 实际 … 秒 / 计数 … → …）`，`Tick` 次数必须大于 0 且等于循环次数。为什么单独一个文件：测试自己的日志此时已关闭、`stdout`/`stderr` 都已改道，`CA_LOG` 写进去看不到。

## 编辑器中的场景资源与网格

`TestReferencedSceneMeshes` 使用隔离的内容根和资源根，经过真实 OBJ 导入器生成 CAMH。它检查 v1/v2 场景资源往返、实例间的 UUID 与可变状态、SaveAll 与单资源提交，以及锁定源或产物时的回滚和重试。quiet 套件在两个后端都运行该用例。

`TestEditorAgentControl` 在临时项目中创建 `Level.scene` 和 `Models/Diamond.obj`。用例操作 CEF 资产行、Hierarchy 实体行和 Inspector 的浮点输入框。每个阶段分别从场景纹理及最终合成视图读取六个样点，检查保存到两个根的字节，再关闭并重开。整窗截图额外验证窗口被遮挡时的场景和 CEF 面板。`TestEditorImGuiShell` 检查空文档的背景、缩放、dock 和真实 CEF 点击。资产树的总行数和展开时的可见行数与资产服务发布的列表核对。

在仓库根执行 quiet 和 desktop 套件。独立壳用例使用已构建的 Debug 测试程序，参数如下，D3D12 使用 `--backend d3d12`。

```powershell
python Tools/run_gpu_regression.py
python Tools/run_gpu_regression.py --suite desktop
.\out\build\x64-debug\bin\GPUBackendTester.exe --test TestEditorImGuiShell --backend vulkan --headless 10
.\out\build\x64-debug\bin\GPUBackendTester.exe --test TestEditorAgentControl --backend vulkan --headless 10
```

## 窗口输入与玩法动作

`CoreTests` 检查两个来源窗口的事件顺序、同一更新内的短按及面板捕获的取消。`TestEditorAgentControl` 通过窗口事件入口操作搜索框，读取实际网页过滤结果，同时检查 SceneView 导航与玩法窗口的隔离。`TestReferencedSceneMeshes` 的桌面路径在独立游戏窗口读取物理 W 的短按、持有、释放及 worker 保留的旧快照。分别用 `--backend vulkan` 和 `--backend d3d12` 运行。

脚本从 `IGameScript.OnUpdate(GameUpdateContext update)` 读取 `update.DeltaSeconds` 和 `update.Input.MoveForward`。同一次更新的脚本共享不可变快照，可将它交给 worker。序号属于游戏会话；切换场景或经过无活动场景的一次更新时继续递增。一次短按可以同时置位 `Pressed` 和 `Released`。

```csharp
public void OnUpdate(GameUpdateContext update)
{
    if (update.Input.MoveForward.Pressed)
        EngineLog.Write($"向前移动，游戏更新 {update.Input.Update}");
}
```

在 Debug 构建后运行 `dotnet run --project Test/GameInputTests -c Debug`。CPU 测试将无窗口按钮源分配给玩家，经实际绑定和脚本分发路径验证两个脚本观察到相同短按，目标撤销会取消持有。独立游戏用例还会在按住 W 时卸载 A、推进空场景更新并加载 B。

系统拼音验收单独启动交互壳。在测试项目内容根放入 `中文.txt`，运行 `TestEditorImGuiShell` 的交互入口，选择微软拼音并点击资产搜索框。输入 `zhongwen`，观察候选框位置，按空格后核对文件行，退格后另起一段拼音并按 Escape。拖出资产页签，在浮窗中重复以上操作，并在组合期间切换到 Inspector。

## 可选 ECS

从仓库根执行。首次运行先构建 Debug 引擎和 CPU 测试用的 WorkerTestHost。编辑器用例共用端口，按顺序执行。正式计时前退出其他测试进程。

```powershell
.\build.bat --config Debug --render-fixtures
.\build.bat --config Debug WorkerTestHost
dotnet run --project Test/EcsCore -c Release
dotnet run --project Test/EcsGame -c Release
python Tools/check_ecs_optional.py --backend vulkan
python Tools/check_game_modules.py --backend vulkan --ecs
dotnet run --project Test/EcsBenchmark -c Release -- out/build/x64-debug/bin/WorkerTestHost.dll --verify-only
```

| 入口 | 检查内容 |
| --- | --- |
| EcsCore | 固定种子字典对照、槽位复用、跨世界拒绝、查询重入与异常恢复 |
| EcsGame | 移除速度后停止移动，同名实体反序导入后按 UUID 投影，文档保存字节保持一致 |
| check_ecs_optional.py | 清洁构建空工程，检查依赖与宿主两次更新 |
| check_game_modules.py --ecs | 真实试玩前后检查原始位置、旧句柄、世界释放和脚本切换。事件保存在脚本输出目录的 modules.ecs |
| EcsBenchmark | 真实 worker 分块与逐实体、串行批量对照。故障注入覆盖改写、槽位复用、场景结束、取消和单块失败。去掉 --verify-only 运行计时 |

## 托管游戏模块

在仓库根运行以下命令。原生宿主测试使用 Debug 产物，编辑器用例按顺序运行，避免争用端口。

```powershell
.\build.bat --config Debug --render-fixtures
dotnet run --project Test/GameModules -c Debug
python Tools/check_game_module_shutdown.py --backend vulkan
python Tools/check_game_modules.py --backend vulkan
```

托管测试使用独立的计数包和采样包，覆盖依赖排序、重复登记、缺失依赖、循环、创建失败回收与移除引用。普通运行在采样器释放时主动抛错，检查计数器仍被释放。编辑器用例检查多轮试玩、停止、关闭窗口以及脚本切换。接入方式见[托管游戏模块](game-modules.md)。

## 工程视口管线

用 `build.bat --config Debug --render-fixtures` 构建独立测试程序集。下列命令在仓库根目录运行。分别将后端设为 `vulkan`、`d3d12`，即可复验两套设备。编辑器验收共用本机端口，按顺序执行。

```powershell
$gpu = 'vulkan'
$tester = 'out/build/x64-debug/bin/GPUBackendTester.exe'
& $tester --backend $gpu --test TestProjectRenderPipelines --suite quiet --headless 1
& $tester --backend $gpu --test TestProjectRenderPipelines --headless 1
& $tester --backend $gpu --test TestReferencedSceneMeshes --suite quiet --headless 1
& $tester --backend $gpu --test TestEditorWindowPanel --headless 3
python Tools/check_project_viewports.py --backend $gpu
& $tester --backend $gpu --test TestCSharpScene --headless 3
& $tester --backend $gpu --test TestEditorAgentControl --headless 3
python Tools/check_shader_editor.py --backend $gpu
```

2D 工程在 64×64 和 96×48 的输出上读回蓝色中心与绿色背景。零尺寸跳过绘制，主动跳过、提交后抛错及过期图提交后的输出为不透明黑色。编辑器用例另外检查最终合成像素、空工程的打开与保存、双视口隔离，以及重载时的延迟切换、登记失败回退和移除注册。每项成功的退出码为 0。

3D 回归同时核对深度遮挡与索引网格、蓝色背景上的红色旧场景三角形、相机导航、预览与试玩独立、保存重开。设置环境变量 `CASCADED_RELOAD_ACCEPTANCE=1` 后运行 TestEditorAgentControl，还会在真实脚本编译中检查观察相机状态及旧程序集回收。

## EngineApi 版本与绑定指纹

先在升级前的 Debug 构建中保存 v12 运行文件。完成 v13 构建后，检查正常启动、错版本、短表、零指纹和同大小异签名，再测试成套升级、双向混用和回退。运行目录、报告与日志均隔离在 tmp 内。脚本成功返回 0，诊断不符或未按预期拒绝会返回非零。

```powershell
python -X utf8 Tools/CodeGen/check_binding_upgrade.py --snapshot tmp/abi12-a2
# 完成 v13 构建后执行以下两行
python -X utf8 Tools/CodeGen/check_binding_upgrade.py --handshake
python -X utf8 Tools/CodeGen/check_binding_upgrade.py --baseline tmp/abi12-a2
```

## 工程视口的提交与回收

构建独立游戏程序集后，在仓库根目录运行下列命令。窗口用例需要桌面会话。第一项覆盖四个工程、预览和游戏、零尺寸与恢复、像素和深度。第二项覆盖两种登记、回调失败、越权执行、跨视口、重载和回收。后两项保持旧工程及空工程的编辑器回归。

```powershell
.\build.bat --config Debug --render-fixtures
python -X utf8 Tools/check_viewport_graphs.py
python -X utf8 Tools/check_viewport_lifecycle.py
python -X utf8 Tools/check_project_viewports.py --backend vulkan
python -X utf8 Tools/check_project_viewports.py --backend d3d12
```

前两个命令默认运行 Vulkan 和 D3D12，可传 `--backend` 选择一个。若有迁移前构建保存的 render-fixtures 目录，向第一项传 `--legacy-fixtures` 加该目录，比对每次读回的整图哈希。旧 Clear 和旧 TwoPass 生命周期工程单独编译，日常回归不需要历史构建。工程图执行次数与窗口呈现次数独立记录。

自动登记用例在 Render 回调返回、宿主提交之前验证旧图、设备、颜色、深度和嵌套附件借用均已失效，再核对当帧工程图恰好提交一次。删去返回时的凭据撤销应触发 `viewport-return-guard` 断言。

## 生成的 GPUGraph 录制接口

运行 Debug 构建后做命令匹配、独立原生基准、双后端逐字节对照和四档 CPU 录制测量。基准会启动多个独立进程，建议避开并行构建。

```powershell
.\build.bat --config Debug --render-fixtures
python -X utf8 Tools/CodeGen/check_graph_records.py
python -X utf8 Tools/check_generated_graph.py --native-only
python -X utf8 Tools/check_generated_graph.py
python -X utf8 Tools/CodeGen/benchmark_graph_builders.py
```

## 图形绑定容器

第二层 TestGraphBindings 在 Vulkan 和 D3D12 上分别执行两次相同的双流图。检查空表、65 项增长、覆盖、引用、参数优先级与释放，读回红蓝绿三个像素并比较整帧。把第二次绘制的颜色缓冲改回第一次的缓冲，右侧像素断言应失败。

```powershell
.\build.bat --config RelWithDebInfo --render-fixtures
$bin = 'out/build/x64-relWithDebugInfo/bin'
$env:CASCADED_TEST_OFFSCREEN = '1'
foreach ($backend in 'vulkan','d3d12') {
    & "$bin/GPUBackendTester.exe" --test TestGraphBindings --backend $backend --headless 2
}
python Tools/CodeGen/benchmark_graph_bindings.py --bin $bin --output tmp/tables.json
```

比较完整构图时，先在对照版构建后保存含 GraphBindingBuild 的 CSharpHost.dll 到 tmp/before.dll，再构建候选并运行 `python Tools/CodeGen/benchmark_binding_graph.py --bin $bin --baseline tmp/before.dll --output tmp/graphs.json`。固定 256 次绘制，分别录入一批和 256 批。只用同配置、兼容依赖的两个版本，测量期间避免并行构建。

## Draw 容量与分层复制

TestGeneratedGraph 检查 0、低估、准确与偏大的容量提示，并用合法图包围截断、超限计数和错误子块。若把容量当作追加上限、把截断块提前入图或忽略最后一个错误指令，结构或像素对照会失败。

对照版和候选版使用相同的托管基准代码并以 RelWithDebInfo 构建。将对照版 CSharpHost.dll 与 Scripting.Managed.dll 一起保存到 tmp/before，保留配套绑定指纹。以下脚本按交替顺序运行两版宿主。仅使用本地同工程且依赖相容的构建。

```powershell
$build = 'out/build/x64-relWithDebugInfo'
python Tools/check_generated_graph.py --build $build
python Tools/CodeGen/benchmark_graph_capacity.py --baseline tmp/before --output tmp/capacity
python Tools/CodeGen/benchmark_graph_capacity.py --summarize-only --output tmp/capacity
```

summary.csv 的耗时单位为纳秒。Field 和 Replay 走完整原生提交入口，Estimate 和 Scan 仅用于比较同入口下的两种解码策略。Native 和 Reserved 额外列出构建、追加批次、追加 Pass、临时对象析构四段。growth.json 的 vectorBytes 为当前 Draw 向量各次容量乘元素大小的累加值，不含分配器开销及上层对象。

分层转移对照运行 `python Tools/CodeGen/benchmark_graph_transfers.py --output tmp/transfers --batch-pass`。按 Draw、Batch、Pass 逐层启用内部转移，最后一组仅转移 Batch 和 Pass。探针在非计时轮次检查绑定节点、两级数组地址和外部缓冲引用数，最终图销毁后引用必须归零。TestGeneratedGraph 另将同一批源对象修改后用于第二张图，分别在原生和 C# 中重复执行两图，并验证末条失效句柄不会污染已提交记录或泄漏临时附件。

## C# 录制器分配与快照

使用相同配置构建 9c45a2d 并把 CSharpHost.dll 和 Scripting.Managed.dll 保存到 tmp/f-before。切回候选版本构建后运行以下命令。

```powershell
$build = 'out/build/x64-relWithDebugInfo'
python Tools/CodeGen/benchmark_graph_recorder.py --baseline tmp/f-before --output tmp/f-measure
python Tools/CodeGen/check_graph_records.py --product-dir "$build/codegen/bindings"
python Tools/check_generated_graph.py --build $build
python Tools/check_viewport_lifecycle.py --build $build
```

比较 summary.csv 的 time 和 allocation 两种独立轮次，分别以纳秒和当前线程的字节计量。payloads.csv 对照实际载荷长度与 SHA-256，按同一路径、规模和绑定分组。TestGeneratedGraph 中的探针在多父追加后修改源、回滚写入、显式销毁或强制 GC，出现快照变化、失效位置错误或提前回收就会失败。

## Game 视口提交阶段分析

使用 RelWithDebInfo 和 --render-fixtures 构建。在有桌面窗口的会话下运行以下命令。测试使用独立工作目录，逐个启动 TestViewportGraphs，会短暂打开游戏窗口。

```powershell
python Tools/check_gpu_timing.py
python Tools/profile_graph_submission.py --self-test
python Tools/profile_graph_submission.py --output tmp/submission
python Tools/profile_graph_submission.py --output tmp/submission --summarize-only
```

完整运行比较 Clear、TwoPass2D、Mesh3D 在 Vulkan、D3D12 下的窗口与离屏 Game 视口。可用 --backend vulkan --project Clear --surface window --runs 1 缩小到一对进程。额外校验帧回读像素，独立审计帧统计调用。丢失必需阶段、时间越界、像素或固定提交次数变化、错误尺寸、验证层报错都会失败。

raw.csv.gz 保留单调时钟事件。calls.csv.gz 用进程分组、帧号和帧内调用序号关联主图、单独上传、呈现及外部等待。summary.csv 以纳秒报告阶段独占时间和包含子阶段的调用总耗时，n 是实际观测数。无对应事件的阶段不补零。窗口 resize 和 settle 分别表示发起调整与后一帧。checks.csv 中 idleWait 和 slotWait 是有条件的 CPU 等待次数。GPU 查询只在独立 TestGPUTiming 中运行，CPU 探针无需时间戳支持。

paired.csv 在每个进程追加 32 对交替顺序的相邻 Tick，比对同进程内 CPU 探针开销。D3D12 的 allocatorReset 与 fenceRebuild 分别统计分配器重置和帧局部围栏重建。它们已从 slot 的独占耗时中扣除。

## D3D12 帧槽复用

在有图形设备的 PowerShell 会话运行。TestComputeBuffer 的额外检查循环三轮，逐字节比对 35 个不同上传源，涵盖 64 KiB、超大块和超出 32 个缓存槽的临时分配。随后运行实际的异步计算和绘制。队列依赖次数少于帧数、读回失败或任一字节不符都会失败。

```powershell
$env:CASCADED_VERIFY_FRAME_UPLOADS='1'
try {
    & 'out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe' --backend d3d12 --suite quiet --test TestComputeBuffer --headless 24 --capture 22 --report tmp/frame-reuse.json
    Get-Content test_output/TestComputeBuffer.log | Select-String 'frame-reuse'
} finally {
    Remove-Item Env:CASCADED_VERIFY_FRAME_UPLOADS
}
python Tools/profile_graph_submission.py --backend d3d12 --output tmp/g1-after
```

正常输出包含 verified 105 uploads 与 queue dependencies 24。checks.csv 应无局部围栏重建，历史采样的 fenceRebuild 字段仍可解析。

## 普通图提交与延迟回收

用两套后端分别执行。每条命令都启动独立进程，故障注入仅在 Debug 下生效。

```powershell
$tester = 'out/build/x64-debug/bin/GPUBackendTester.exe'
foreach ($api in 'vulkan','d3d12') {
    & $tester --backend $api --test TestOrdinaryGraphRetirement --headless 1
    try {
        $env:CASCADED_TEST_FAIL_GRAPH_HANDOFF = '1'
        $env:CASCADED_TEST_ORDINARY_HANDOFF = '1'
        & $tester --backend $api --test TestDeferredGraphQueues --headless 1
    } finally {
        Remove-Item Env:CASCADED_TEST_FAIL_GRAPH_HANDOFF,Env:CASCADED_TEST_ORDINARY_HANDOFF
    }
}
try {
    $env:CASCADED_TEST_DISABLE_TIMELINE = '1'
    & $tester --backend vulkan --test TestOrdinaryGraphRetirement --headless 1
} finally {
    Remove-Item Env:CASCADED_TEST_DISABLE_TIMELINE
}
python Tools/check_gpu_timing.py
python Tools/check_submission_pairs.py
python Tools/profile_graph_submission.py --self-test
```

Debug 用独立信号暂时阻塞真实图形队列，进入池满等待时由另一线程放行，750 毫秒后强制放行防止卡死。正常路径要求 `[ordinary]` 前两次 Vulkan 或前四次 D3D12 返回时完成查询仍为 Pending（query=1），所用上下文各不相同，下一次才出现 contextWait。超时放行不能算通过。禁用时间线后改查每张纯图形图一次同步等待。返回后立刻改写借用的上传字节，随后重复录制同一个图并切换采样视图，核验 12 组像素和 WaitIdle 后最后引用释放。故障测试要求普通入口不重播已提交前缀，后续提交被拒绝。

`TestCefWebPanel` 与 `TestEditorAgentControl` 使用同一编辑器监听地址。验证面板图外复制与编辑器生命周期时依次运行，避免端口冲突。

## Vulkan 提交合并和同步回归

```powershell
python Tools/check_frame_submission.py --output tmp/frame-submission
python Tools/profile_graph_submission.py --backend vulkan --verify-merged --output tmp/g2-after
python Tools/check_viewport_lifecycle.py --backend vulkan --build out/build/x64-relWithDebugInfo --results tmp/g2-views
```

check_frame_submission.py 在测试进程中显式启用 Khronos 同步验证，需要安装 Vulkan SDK 的验证层。该检查与正式计时分开。TestDoublePass 将已知颜色经过五张临时图像传递到外部目标，连续八轮验证全部像素并要求实际发生别名复用，每张图只提交一次。同步路径等待一次，延迟路径须保留完成点且没有批次 CPU 等待。另跑异步计算、上传、GPU 计时、采样纹理和常量颜色。即便测试程序返回成功，VUID、同步错误或未确认验证层启用也会失败。使用 --backend d3d12 可单独执行 G1 回归。

--verify-merged 仅用于三个已知纯图形队列样例，逐次核对有诊断事件的图。deferredSubmit 在可靠信号和资源保活建立后标记，contextWait 表示等待回收执行上下文，batchWait 表示同步等待批次。旧样本仍按原有等待计数复算。带独立计算命令的其他图仍按原队列依赖提交。

### G3 Vulkan 提交对照

第三层执行 `python Tools/check_submission_pairs.py`。将合并路径的模拟提交数从 2 改为 4、改变像素或破坏配对长度必须被拒绝。真实窗口和离屏分别用 `python Tools/benchmark_vulkan_pairs.py --project Mesh3D --surface window --output tmp/mesh-window` 与 `--surface offscreen --output tmp/mesh-offscreen`。两个模式的窗口提交数相同或出现像素差异时失败。参数与统计口径见 Tools/SubmissionProfiling.md。

### G4 Nsight Vulkan 追踪

第三层运行 `python Tools/check_trace_vulkan.py`，覆盖空 NVTX、丢失提交、GPU 调试标签重复计时、无效指标和权限错误。Windows 上按 Tools/SubmissionProfiling.md 的 Systems 和 Graphics 示例分开跑。Systems 必须拿到 1000 个主线程稳定帧并逐帧关联提交和命令缓冲，Graphics 必须生成非空轨迹和真实 SM 活动。标记关闭后复跑 `python Tools/check_frame_submission.py`。

### G5 同进程切换

第三层 `python Tools/check_submission_pairs.py` 验证 ABBA/BAAB、逐块提交等待和计时样本数，调换起始路径或破坏等待计数必须失败。完整命令 `python Tools/diagnose_vulkan_submission.py --output tmp/g5-pairs`，同一命令加 `--replay` 离线重算。丢失区块、尺寸或像素不一致、结果与摘要不符时必须失败。

### H2 跨图完成点和延迟回收

从仓库根目录运行 Debug 测试器。每个用例在单独进程内执行真实设备提交，采集日志时保留各自的结果目录。

```powershell
$env:CASCADED_TEST_OFFSCREEN = '1'
try {
    New-Item -ItemType Directory -Force tmp/h2-graphs | Out-Null
    foreach ($gpu in 'vulkan','d3d12') {
        foreach ($case in 'TestDeferredGraphTransfers','TestDeferredGraphQueues') {
            $tag = "tmp/h2-graphs/$gpu-$case"
            python -c "import subprocess,sys; subprocess.run(['out/build/x64-debug/bin/GPUBackendTester.exe','--backend',sys.argv[1],'--test',sys.argv[2],'--headless','1','--report',sys.argv[3]],timeout=90,check=True)" $gpu $case "$tag.json"
            $result = $LASTEXITCODE
            Copy-Item "test_output/$case.log" "$tag.log" -ErrorAction SilentlyContinue
            if ($result -ne 0) { throw "$gpu $case failed" }
        }
    }
} finally {
    Remove-Item Env:CASCADED_TEST_OFFSCREEN
}
```

`TestDeferredGraphTransfers` 连续发出 12 组上传图和采样绘制图。上传目标在各组之间共用，CPU 在每次提交后立刻覆盖原上传数据。等完成点后，12 张离屏图的中心像素须分别包含该组原始上传值。Vulkan 的每张纯图形图须只提交一次。

`TestDeferredGraphQueues` 提交计算写、图形读取、计算覆写和再次图形读取。两张结果分别显示左、右三角形，D3D12 的每次跨队列交接还须记录 GPU 等待。两例记录实际队列完成值、提交数、CPU 批次等待及非阻塞查询命中。异步路径核对设备与代际，按 10 秒上限等待联合完成点，随后检查排空释放测试资源的最后引用。若设备过快而所有查询已完成，日志会显示零次 Pending。

将第二张图的纹理上传跳过、让第一次绘制读取覆写后的顶点、移除 D3D12 跨队列等待或在排空后保留一个资源强引用，均会触发对应断言。提交耗时与是否实际处于 Pending 取决于硬件。没有通过人为暂停物理队列制造长尾。

资源粒度检查也使用上面两个后端的 `TestDeferredGraphQueues`。查看 `[graph-use]` 中各阶段成功发出的信号、跨队列等待和资源发布记录（event 依次为 0、1、2）。生产图同时计算写 X、图形清空 Y。独立队列应分别发布各自的点，后续计算前缀不能继承 Y 的等待。换一个句柄读取 X 仍须获得生产结果。Y 的默认采样视图和红通道视图必须指向同一对象，着色器将采样结果的透明度写到蓝通道，中心像素应分别为蓝、黑。Debug D3D12 另用真实规划函数检查兼容读取等待写者 3、后续覆写等待读者 7。单队列或同步回退单列，不能据此判断独立队列并行性。

同样的无窗口命令将测试名换成 `TestGraphSubmissionFixture`，用受控完成值模拟 Y 迟到，验证 X 可前进、整图上下文仍不可回收。给 X 注入 Y 的依赖或移除覆写前的读者依赖时，断言须能识别错误。该项不测 GPU 耗时。

同一传输测试另用两个句柄局部覆写同一缓冲，在两条 CPU 线程发出 32 次提交，按实际完成点核验共享和独立纹理的读回。Debug 独立进程设置 `CASCADED_TEST_FAIL_GRAPH_HANDOFF=1` 后单跑 `TestDeferredGraphQueues`，在 Vulkan 跨队列族 release 后中断或在 D3D12 模拟尾信号失败，验证只有已发布的前缀可查且后续图被拒。该故障用例要求独立计算队列。单独设置 `CASCADED_TEST_DISABLE_TIMELINE=1` 可验证 Vulkan 退回图形队列同步提交，不能与前述故障选项混用。

### H1 与 H3 历史样本复算

H1 和 H3 的在线试验已退役。下列命令把归档输入复制到独立目录，再离线生成摘要。H1 检查逐块命中和图、围栏、呈现计数，H3 校验逐帧顺序、尺寸、呈现次数与像素哈希。历史记录分别见 [H1 验收](../openspec/changes/archive/2026-12-15-measure-vulkan-main-graph-idle/evidence/results.md) 和 [H3 验收](../openspec/changes/archive/2026-12-15-retire-viewport-graphs-on-completion/evidence/h3-results.md)。

```powershell
$h1 = 'openspec/changes/archive/2026-12-15-measure-vulkan-main-graph-idle/evidence'
$h3 = 'openspec/changes/archive/2026-12-15-retire-viewport-graphs-on-completion/evidence/h3'
New-Item -ItemType Directory -Force 'tmp/h4-h1-replay','tmp/h4-h3-replay' | Out-Null
Copy-Item "$h1/environment.json","$h1/raw.jsonl.gz" 'tmp/h4-h1-replay'
Copy-Item "$h3/environment.json","$h3/raw.jsonl.gz" 'tmp/h4-h3-replay'
python -B -X utf8 Tools/measure_main_idle.py --summarize-only --output tmp/h4-h1-replay
python -B -X utf8 Tools/measure_viewport_frames.py --summarize-only --output tmp/h4-h3-replay
```

H1 输出 `summary.json` 和 `frames.jsonl.gz`。H3 输出 `summary.json` 和 `overview.csv`。三份摘要均可与归档文件逐字节比较，压缩的 JSON 先解压。

### 接口封装守卫与双模式探针构建

`Tools/check_interface_encapsulation.py` 校验三类封装红线：① `Interface/` 与 `CACore/header/` 公共头不含测试探针头、`CA_SHADER_LIFETIME_PROBES`、`GRAPH_DEPENDENCY_PROBE_EXPORT`、`InstallGraphDependencyProbe`、`*ForTest`、`GS_EVENT`/`IV_EVENT` 等测试/探针符号；② `Interface/`、`CACore/`、`D3D12RenderBackend/`、`VulkanRenderBackendNew/` 零 `Tools/` 或 `Test/` 包含（含首行 UTF-8 BOM 与 Windows 反斜杠路径）且零跨后端私有头包含；③ 普通构建（`CA_SHADER_LIFETIME_PROBES=OFF`）双后端 DLL 导出表采用**封闭白名单**校验：RelWithDebInfo 生产普通构建零测试专用探针导出，Debug 普通构建仅额外允许既有 3～4 个 `#ifndef NDEBUG` 历史测试钩子（`FailNextGraphHandoffForTest`、`TestGraphQueueGate`、`TestOrdinaryGraphResult` 及 D3D12 `TestGraphReadBeforeOverwrite`），任何未登记或 `CA_SHADER_LIFETIME_PROBES` 探针导出均失败（可选 `--probe-build-dir` 校验探针构建中对应符号存在）。

```powershell
# 静态源码 + 普通构建导出表校验（Debug / RelWithDebInfo 均可）
python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo
python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug

# 自测 8 类红态变异（公共头宏/ForTest/探针文件、后端 Tools/Test 包含、BOM/反斜杠、跨后端包含）
python -B -O Tools/check_interface_encapsulation.py --self-test

# 需要运行探针构建同步/内存回归时，经 build.py 显式开启并在验收后切回普通构建
python build.py --with-probes --offline-fetch --with-tracy
python -B -O Tools/check_interface_encapsulation.py --probe-build-dir out/build/x64-relWithDebugInfo
.\build.bat --offline-fetch --with-tracy --render-fixtures
```

**怎么把它弄红**：在 `Interface/` 任一公共头加入 `CA_SHADER_LIFETIME_PROBES` 或 `*ForTest`、在渲染后端加入 `Tools/`/`Test/RenderProbes/` 相对包含或跨后端私有包含、在普通构建 DLL 新增白名单外导出，或对探针构建目录传入 `--build-dir`，均会以退出码 1 拒绝并点名违规文件与符号。

### 异步资源读回回归（`TestAsyncReadback`）

`Test/GPUBackendTester/AsyncReadbackTest.inc` 覆盖外部纹理与非直读外部缓冲的真异步回读：

- 门控队列非阻塞提交（Debug 与 `--with-probes` 构建启用 `TestGraphQueueGate`）：`Readback()` 在门控阻塞时立即返回、`!IsReady()` 且 `dst` 保持原哨兵；打开门控后 `IsReady()` 转真，`Wait()` 写入精确像素/字数据且幂等。
- 跨图覆写与源资源提前释放：提交回读后立刻释放源 `shared_ptr` 并向同一源资源提交覆写图，验证 `Wait()` 仍读回旧版快照且源资源经 `weak_ptr` 见证在完成后归零。
- 未 `Wait()` 直接 `Reset()`/析构、跨队列 Compute 写后直接回读，以及设置 `CASCADED_ASYNC_READBACK_SHUTDOWN=1` 在独立进程中验证在途 token 存在时提前调用 `CRenderBackend::Release()` 安全排空。

```powershell
out/build/x64-debug/bin/GPUBackendTester.exe --backend d3d12 --test TestAsyncReadback
out/build/x64-debug/bin/GPUBackendTester.exe --backend vulkan --test TestAsyncReadback
$env:CASCADED_ASYNC_READBACK_SHUTDOWN='1'; out/build/x64-debug/bin/GPUBackendTester.exe --backend vulkan --test TestAsyncReadback; Remove-Item Env:CASCADED_ASYNC_READBACK_SHUTDOWN
$env:CASCADED_TEST_DISABLE_TIMELINE='1'; out/build/x64-debug/bin/GPUBackendTester.exe --backend vulkan --test TestAsyncReadback; Remove-Item Env:CASCADED_TEST_DISABLE_TIMELINE
```

### CodeGen 与哈希来源盘点自检

```powershell
# 盘点仓库全部哈希键来源（干净仓库应返回 0 个来源不明，退出码 0）
python -B Tools/CodeGen/check_hash_sources.py
# 正反例自检（干净样本=0；未知自定义结构体=1；注释掉 CA_HASH_BY_BYTES=1）
python -B Tools/CodeGen/check_hash_sources.py --self-test
# 强制全量生成单次通过（自动预置占位 + 同批生成头依赖补跑 + 绑定孤儿产物清理）
python build.py --codegen-all --no-configure --offline-fetch --with-tracy
```

### ImGui 退出与多视口清理专项回归（`TestImGuiTeardown`）

`Test/GPUBackendTester/ImGuiTeardownTest.inc` 独立进程覆盖 4 条退出路径：① 未初始化/未链接上下文与重复 `Release()`、`ReleaseViewportContext(nullptr)`；② 空主窗口与空初始化图触发部分初始化失败回滚；③ 主窗口渲染后重复 `Release()`；④ 多视口次级 OS 平台视口（`Viewports.Size >= 2`）直接 `Release()`，验证 `IsViewportPoolEmpty() == true` 且 OS 窗口计数恢复初始基线。

```powershell
out/build/x64-debug/bin/GPUBackendTester.exe --backend vulkan --headless 1 --test TestImGuiTeardown
out/build/x64-debug/bin/GPUBackendTester.exe --backend d3d12 --headless 1 --test TestImGuiTeardown
```

### 旧 `shLib-v2` 迁移诊断与 `float4`/`uint4` 纹理标量隔离回归（`TestLegacyShLibCompat`）

`Test/GPUBackendTester/LegacyShLibCompatTest.inc` 剥离新编 `shLib-v4` 的 `CAEU0001`/`CALT0001` 尾部构造真实 `shLib-v2` 样本（附合法 SHA-256 清单），在 Vulkan 与 D3D12 上覆盖：① `MountedLibraryFormatVersion` 版本查询与旧库按名查询（`FindShaderStructData`/`CreateShaderStruct`）兼容；② `CreateDeclaredShaderStruct` 与 `RequireTargetLayout` 对 `shLib-v2` 给出包含库名、块/模块、旧版本与 `Reimport` 指引的拒绝诊断；③ 损坏重载库失败并保留原 `LegacyV2` 挂载；④ 升级 `shLib-v4` 后 `Texture2D<float4>` 与 `Texture2D<uint4>`（stencil 视图）跨声明拒绝、错配纹理视图零提交拒绝，以及正确绑定双后端真实绘制与精确像素读回。

```powershell
out/build/x64-debug/bin/GPUBackendTester.exe --backend vulkan --test TestLegacyShLibCompat
out/build/x64-debug/bin/GPUBackendTester.exe --backend d3d12 --test TestLegacyShLibCompat
```

### 可选 3D 数学、位姿约定、层级变换、射线拾取、三轴 Gizmo 与 SceneView 自由相机回归（`Test/Math3DTests`）

`Test/Math3DTests/Math3DTests.csproj` 零 Jolt/GPU 依赖地验证 `Packages/Math3D` 的复合 TRS、奇异角邻域与 `q/-q` 四元数/欧拉往返、非法输入不污染目标、相机 `[0,1]` 深度与非方形视口 NDC 坐标及缩放隔离、`SceneViewCamera3D` 全手势与 40B/32B 热重载往返、`TransformHierarchy3D` 三级嵌套+非均匀缩放+`Reparent`+自引用/环/缺失父引用/退化矩阵保护与 1000 层深链无栈溢出、`RayPicking3D` 视口反投影/前后遮挡/非均匀缩放排序，以及 `TransformGizmo3D`（`3D-07` 平移/旋转/缩放三轴命中、父子局部换算、取消回滚与叠加顶点生成），支持 `--negative` 错序反例对照；`ViewportFrame.RequestSelection`/`RequestTransformEdit` 生命周期与 `Preview`/`Cancel`/`Commit` 脏标记守卫由 `Test/GameInputTests` 验证，双后端编辑器导航、点选拾取与 Gizmo 拖拽/取消/保存随 `TestEditorAgentControl` 验证，父子变换联动、保存重开、试玩隔离与环/缺失父引用容错随 `TestReferencedSceneMeshes` 在 Vulkan 与 D3D12 上端到端验证。

```powershell
dotnet run --project Test/Math3DTests/Math3DTests.csproj -p:NuGetAudit=false
dotnet run --project Test/Math3DTests/Math3DTests.csproj -p:NuGetAudit=false -- --negative
# 含 ViewportFrame.RequestSelection、EditorScenePlay、3D-10 FixedStepClock 与 3D-13 五动作输入回归
dotnet run --project Test/GameInputTests/GameInputTests.csproj -p:NuGetAudit=false
out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe --backend vulkan --headless 2 --test TestEditorAgentControl
out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe --backend d3d12 --headless 2 --test TestEditorAgentControl
out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe --backend vulkan --headless 2 --test TestReferencedSceneMeshes
out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe --backend d3d12 --headless 2 --test TestReferencedSceneMeshes
```

### 可选 Jolt 物理（场景刚体、空间查询与角色控制器）回归（`Test/Jolt`）

通过 CMake 构建 `Packages/Jolt`（产出 `CascadedJoltNative.dll` 与 `JoltWorkerTests.exe`），再运行 `JoltWorkerTests.exe` 与 `Test/Jolt/Managed/NativeModuleTests.csproj`，验证真实 Jolt worker 池、`3D-01` 四元数/欧拉往返、`3D-11` 地面/斜坡/动态箱球胶囊体实例化与试玩隔离/重复试玩一致性、`3D-12` 按层过滤射线/形状扫掠/重叠查询与实体 UUID 关联、`3D-13` 3D 角色控制器（落地、30° 斜坡、65° 陡坡阻挡与下滑、30Hz vs 120Hz 固定步长跳跃与推箱），以及可回收程序集卸载（`collected=3`）。

```powershell
# 配置并构建 Packages/Jolt（若离线环境已有 JoltPhysics 源码，可追加 -DFETCHCONTENT_SOURCE_DIR_JOLTPHYSICS=<path>）
cmake -S Packages/Jolt -B out/jolt -DCA_JOLT_TESTS=ON
cmake --build out/jolt --config Release
$env:PATH = (Resolve-Path 'out\build\x64-relWithDebugInfo\bin').Path + ';' + $env:PATH
out\jolt\JoltWorkerTests.exe (Resolve-Path 'out\build\x64-relWithDebugInfo\bin\WorkerTestHost.dll').Path
$hostAsm = (Resolve-Path 'out\build\x64-relWithDebugInfo\bin\Scripting.Managed.dll').Path
dotnet build Test\Jolt\Fixture\Scripting\Game\Cascaded.Game.csproj -p:NuGetAudit=false "-p:GameHostAssembly=$hostAsm" -o out\jolt\fixture -v minimal
dotnet run --project Test\Jolt\Managed\NativeModuleTests.csproj -p:NuGetAudit=false -- out\build\x64-relWithDebugInfo\bin\WorkerTestHost.dll out\jolt\fixture\GameScripts.dll Test\Jolt\Fixture\CAResources
```

### 项目侧第三人称 3D 物理沙盒回归（`Samples/PhysicsSandbox3D`、`3D-14`）

`Samples/PhysicsSandbox3D` 完全留在项目侧独立构建（不进入引擎默认构建或 2D/Empty 产物），通过 `Samples/PhysicsSandbox3D/build.py` 编译到 `out/samples/PhysicsSandbox3D/` 后，可用 `TestPhysicsSandbox3D` 在 Vulkan/D3D12 上验证编辑器预览立体光照、试玩物理步进与第三人称跟随相机、编辑文档隔离与重复试玩确定性，并用 `Test/PhysicsSandboxTests` 直接在 `Scenes/Sandbox.scene` 上验证推箱、跳跃、爬 30° 斜坡与重复试玩一致性。

```powershell
python Samples/PhysicsSandbox3D/build.py --build-dir out/build/x64-relWithDebugInfo
out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe --backend vulkan --headless 2 --test TestPhysicsSandbox3D
out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe --backend d3d12 --headless 2 --test TestPhysicsSandbox3D
$env:PATH = (Resolve-Path 'out\build\x64-relWithDebugInfo\bin').Path + ';' + $env:PATH
dotnet run --project Test/PhysicsSandboxTests/PhysicsSandboxTests.csproj -p:NuGetAudit=false -- out/build/x64-relWithDebugInfo/bin/WorkerTestHost.dll out/samples/PhysicsSandbox3D/CascadedJoltNative.dll Samples/PhysicsSandbox3D/CAResources/Scenes/Sandbox.scene
```

### 维度无关独立编辑器启动器与双后端验收（`CascadedEditor.exe`、`3D-15`）

默认构建同时在 `bin/` 下产出脱离 `GPUBackendTester.exe` 的独立可执行入口 `CascadedEditor.exe`（项目无关、维度无关，不硬编码任何 3D 示例或物理包）。直接交互打开任意 2D/3D 工程时必填 `--project <dir>`，可选 `--scene`、`--assembly`、`--backend vulkan|d3d12`、`--width`/`--height` 或 `--headless <frames>`；若项目根存在 `EditorProject.json`，自动应用其 `defaultScene` 与 `gameAssembly`。

```powershell
# 交互启动纯 2D 项目或 3D 物理沙盒（PhysicsSandbox3D 需先运行 python Samples/PhysicsSandbox3D/build.py）
out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --project Samples/TwoPass2D --backend vulkan
out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --project Samples/PhysicsSandbox3D --backend vulkan

# 自动化无头验收（覆盖 2D/3D 双后端零弹窗启动、自动打开 Scenes/Sandbox.scene、四类负向 CLI 与零残留进程）
python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe
python Tools/check_editor_launcher.py --exe out/build/x64-debug/bin/CascadedEditor.exe
```

### 编辑器运行时响应性、慢帧自诊断与热路径日志门控（`ED-01`）

- **纯净默认环境零阻塞**：ImGui 壳路径的 CEF CDP 与逐帧诊断统一为显式 opt-in（`CASCADED_EDITOR_FRAME_DIAGNOSTICS=1` 或 `CASCADED_CEF_CDP_PORT`），未设置时默认关闭、零 15 秒连接超时；带预编译 `GameScripts.dll` 启动时 `GameScriptCompiler` 仅采样初始源码指纹并在真实磁盘改动后触发后台编译。
- **交互 VSync 与最小化节流**：可见窗口模式下 `CascadedEditor.exe` 默认启用 `CASCADED_VSYNC=1`（Vulkan `eFifo` / D3D12 `Present(1, 0)`，可通过 `CASCADED_DISABLE_VSYNC=1` 关闭以测无上限帧率）；主窗口最小化（`0x0`）时跳过 ImGui 与 SceneView 3D GPU 提交并节流休眠。
- **双层慢帧看门狗**：非模态单帧超过阈值（默认 `100ms`，可通过 `CASCADED_EDITOR_SLOW_FRAME_MS` 覆盖）时，C++ 侧在 stderr 输出 `[CascadedEditor][SlowFrame]`（`windowPump`/`mainPump`/`scriptTick`/`imgui`/`gpuExecute`/`modalResize`），托管侧在 stderr 输出 `[CascadedHost][SlowTick]`（`editorService`/`cef`/`scene`/`game`）；退出行输出 `steadyMaxFrameMs` 与 `steadyP95FrameMs`。
- **热路径日志开关**：Vulkan、D3D12、`CSharpHost` 与 `Host.cs` 的高频逐帧调试日志默认关闭，需要排查帧细节时可显式设 `CASCADED_VERBOSE_FRAME_LOGS=1` 重新开启。

### 产品级编辑器双门禁验收（`ED-02`）

独立编辑器验收分为两层，均直接以 `CascadedEditor.exe` 为被测产品且全部断言经 `require()` 守护（通过 `python -O` 校验）：

1. **纯净环境静默门禁（默认模式，无人值守必过）**：子进程剥离全部继承 `CASCADED_*` 环境变量，在 Vulkan 与 D3D12 双后端上验证 `--headless 15` vs `--headless 35`（`boundFrames=35`、`steadyMaxFrameMs`、稳态每帧日志增量 `< 256 B/帧`、总日志 `< 64 KiB`）、`CASCADED_EDITOR_SLOW_FRAME_MS=1` 慢帧看门狗自检、零无故启动重编与零 `.cascaded/` 改动、原子新程序集优先、零可见弹窗、零残留进程与零临时目录泄漏。
2. **真实桌面交互门禁（`--interactive`，解锁桌面必过）**：经真前台 Win32 `SendInput`（锁屏或无法置前台返回退出码 `3` `ENVIRONMENT_BLOCKED`，`finally` 还原光标）+ 结构化 `ui-query`（含 `shell_scene_rt`/`scene_selection`/`scene_play`/`dpi_scale`/`inspector_run_rect`/`inspector_stop_rect`，不开启 CDP）+ GPU 离屏镜像 `ui-screenshot`（不依赖 `PrintWindow`），在 Vulkan 与 D3D12 双后端完整验证：DPI 有效 → 最大化（≤ 1s 同步）→ 最小化 1s / 恢复 → 自定义尺寸 → 真实左键点选（Gizmo 可见）→ 右键拖拽旋转相机 / 滚轮 / `F`/`W`/`E`/`R` → 点击「运行」进入 Play 窗、`W`/`Space` 玩法输入、Play 窗缩放与 OS `X` / 「停止」双路径关闭 → `Sandbox.scene` 零改动 → 导出关键态 PNG 供视觉核对。

```powershell
# 1) 纯净环境静默门禁（RelWithDebInfo 与 Debug，验证 python -O 不可剥离）
python -O Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe
python -O Tools/check_editor_launcher.py --exe out/build/x64-debug/bin/CascadedEditor.exe

# 2) 真实桌面交互门禁（需在已解锁桌面执行；锁屏返回退出码 3 = ENVIRONMENT_BLOCKED）
python -O Tools/check_editor_launcher.py --interactive --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --backends vulkan d3d12
```

### 外部独立工程与只读 Engine SDK 端到端验收（`PROJ-01`）

`Tools/stage_engine_sdk.py` 可组装脱离源码仓库的只读自包含 Engine SDK（`sdk-manifest.json`、`bin/`、`tools/`、`sdk/{msbuild,managed,packages}/`、`templates/{empty,2d,3d}/`），`Tools/cascaded_project.py` 提供 `new` / `build` / `info` 子命令。在仓库外 `%TEMP%` 完整验证组装、新建、包隔离构建、未预编冷加载、双后端编辑器加载、`.cs`/`.slang` 实时热重载、独立导出与 `CascadedPlayer.exe` 双后端非空白渲染、8 项负向输入保护及只读 SDK 零写入快照断言：

```powershell
python -O -B Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo
python -O -B Tools/check_external_project.py --build-dir out/build/x64-debug
```

### 编辑器内置工程管理器双门禁验收（`PROJ-02`）

`CascadedEditor.exe` 支持单二进制双模式：无参交互启动或 `--project-manager` 进入内置 ImGui 工程管理器（零 CEF 子进程、最近工程持久化至 `%APPDATA%\CascadedEngine\recent_projects.json`，可用 `CASCADED_RECENT_PROJECTS_FILE` 隔离覆盖），打开或新建外部工程后按白名单环境变量隔离干净移交至 `CascadedEditor.exe --project "<dir>"` 并优雅退出原管理器进程；`--headless` 模式缺目标参数继续非零拒绝：

```powershell
# 1) 静默门禁（CJK 静态覆盖、负向 CLI、双后端 --project-manager --headless 10 零可见窗零 CEF）
python -O -B Tools/check_project_manager.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe
python -O -B Tools/check_project_manager.py --exe out/build/x64-debug/bin/CascadedEditor.exe

# 2) 真实桌面交互门禁（双后端真前台 SendInput 新建外部 3D 工程并无缝移交进入编辑器；锁屏返回退出码 3）
python -O -B Tools/check_project_manager.py --interactive --backends vulkan d3d12
```

### 类型级资产身份策略与编辑器自动重导入/热重载回归（`ASSET-05`、`ASSET-07`）

- **`ASSET-05`（`AssetIdentityPolicy` + `check_assets.py` 对齐）**：`Test/GameInputTests` 验证 `AssetTypeCapabilities.RegisterIdentityPolicy` / `ResolveIdentityStorage`、脚本热重载清理、非法组合与 `.meta` 注册拦截、`EnsureIdentity` 拒绝 `None` 类型、`RenameEntry`/`DuplicateEntry` 跨身份策略、`CAAssets` `rootHint` 边界守卫与 `EmbeddedHeader` 改后缀守卫；`Tools/test_check_assets.py` 以 `require()`（`-O` 安全）回归双根目录跨界混放、违规 `.meta`（`.cs`/`.scene`/目录/自定义 `None` 或结构化 JSON 信封）、重复/孤儿/损坏 `.meta` 及 `EditorProject.json` `assetIdentityPolicies`（含损坏/非对象清单拒绝）。
- **`ASSET-07`（`EditorAssetReimporter` + `AssetHotReloadHub`）**：`Test/GameInputTests`（`AssetAutoReimportTests`）、`Test/Audio/AudioPackageTests`（`TestAudioAutoReimportAndHotReload`）与 `Test/RuntimeUI/RuntimeUiPackageTests`（`TestAssetHotReloadHubPushReload`）分别覆盖内置 PNG/OBJ 与可选包 Audio/RuntimeUI 自动增量重导入、SHA-256 哈希跳过、坏文件与坏 `.wav.meta` 保活及恢复、文件与中文目录改名及混合 `I2` 哈希校验安全镜像删除（保护手工覆盖产物）、单根模式转发、产物路径穿越防护、Play 期延后发布、`AssetHotReloadHub.ClearForOwner` 按属主清理、以及 `AssetDatabase.TryReloadSlotInPlace` / `AssetInspector.TryReloadExternal` 全量激活与非激活脏文档保护及干净文档外部重载；`Tools/check_external_project.py` 步骤 `[6b/10]` 在外部 `TwoDApp` 与只读 Engine SDK 上端到端验证运行中编辑器实时 PNG/OBJ 自动重导入（落盘 `CATX`/`CAMH` 字节校验）、同内容跳过、坏文件逐字节保活恢复、外部 `CAAssets/` 修改热重载与只读 SDK 零写入。

```powershell
dotnet run --project Test/GameInputTests/GameInputTests.csproj -p:NuGetAudit=false
dotnet run --project Test/Audio/AudioPackageTests/AudioPackageTests.csproj -p:NuGetAudit=false
dotnet run --project Test/RuntimeUI/RuntimeUiPackageTests/RuntimeUiPackageTests.csproj -p:NuGetAudit=false
python -O -B Tools/test_check_assets.py
python -O -B Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo
```

### 场景级大场景 `O(k)` Undo/Redo 与 Hierarchy 实体编辑回归（`ED-07`）

- `Test/GameInputTests`（`SceneUndoRedoTests`）验证 `IUndoOperation` / `UndoHistory` 双维预算与按 `OwnerInstance` 热重载清理、Gizmo 连续拖拽合并单步 `TransformDeltaOp`、退回保存基线自动归零 `Dirty`、Hierarchy 新建/复制/重命名/删除实体及原子清理与恢复悬空 `transform.parent`、**10,000 实体大场景 `O(1)` 单实体增量压测**（硬断言单步操作数 `= 1`、`EstimatedBytes < 2048` 且未改实体引用零重建）及 Play 期屏蔽守卫；`Tools/check_project_manager.py` 校验 235 个唯一中文 UI 字形全覆盖，双配置静默门禁与双后端真桌面 `--interactive` 门禁覆盖顶部「编辑」菜单、Hierarchy 底部操作栏与 Inspector 实体重命名。

### 实体级可挂载 C# 行为脚本回归（`SCRIPT-01`）

- `Test/GameInputTests`（`EntityBehaviorTests`）验证 `EntityBehavior` / `[EntityScript]` / `[Inspectable]` 6 类字段元数据发现与默认值采样、重复脚本 ID / 缺公有无参构造 / 非 `EntityBehavior` 快速失败、`.scene` v5 纯加法 `"scripts"` 往返与无脚本场景零变更字节兼容、未知脚本与未知字段无损保活、`3D-09` 子场景脚本覆盖同步与回写、`EntityBehaviorHost` 完整生命周期（`OnStart` / `OnUpdate` / 同步 `FixedStepClock.SingleStepRequestCount` 的 `OnFixedUpdate` Pause+Step / 逆序 `OnDestroy`）、单脚本异常隔离与试玩副本隔离、`ScriptDeltaOp` 撤销重做、`builtin.entity-behavior` 模板生成，以及动态可回收程序集 `Retire()` 后 GC 彻底卸载。
- `Tools/check_external_project.py` 步骤 `[7d/10]` 在外部 `BehaviorApp` 与只读 Engine SDK 上验证挂载 `OrbitProofBehavior` 后：编辑器编辑态零执行、导出便携式 `CascadedPlayer.exe` 后自动执行 `OnStart`/`OnFixedUpdate`/`OnUpdate`/`OnDestroy` 并真实推进实体 `Transform`。

### 资产浏览器真实图像缩略图回归（`ED-08`）

- `Test/GameInputTests`（`AssetThumbnailTests`）验证 `AssetThumbnails` `.png`/`.jpg`/`.bmp` 原字节直出、含 `+` 文件名经 `EditorService.TryExtractRawQueryParam` 保留原义、`256×128` `CATX` `.tex` 等比箱滤波下采样为精确 `128×64` RGBA8 PNG 像素校验、小图不放大、`ETag` `304` 命中与改盘失效、有界 64 项 LRU 淘汰与清理，以及 `../`/绝对路径/`.cs`/`.scene`/`obj/`/`.cascaded/`/损坏 `.tex`（`422`）/超大 >16 MiB（`413`）/Windows Junction（`403`）安全拦截；`Tools/check_external_project.py` 步骤 `[6b/10]` 在运行中编辑器真机校验 `GET`/`HEAD`/`POST` `/api/thumb`（`200` PNG、`304` ETag、`200` `.tex` PNG、`400`/`403` 穿越、`415` `.cs`、`405` POST），`TestEditorAssetBrowser` 与 `TestCefWebPanel` 验证既有 DOM/CDP 契约零回归。

### 只读 Engine SDK RuntimeUI 默认资源、离屏渲染与双后端外部 E2E 回归（`SDK-01`）

- `Test/RuntimeUI/RuntimeUiPackageTests` 校验 `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang` 与 `Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang` 逐字节一致，及 `RuntimeUiGpuRenderer.RenderOverlay` / `RenderToTarget` 空参守卫。
- `Test/RuntimeUI/RuntimeUiGpuFixture` + `Test/GPUBackendTester` (`TestRuntimeUiGpu`) 在 Vulkan 与 D3D12 双后端（RelWithDebInfo 与 Debug）除覆盖既有 Frame 1–2 叠层与点击外，新增 Frame 3（`RenderToTarget` 渲染至离屏纹理并合成到绿色背景）与 Frame 4（隐藏文档后 `DrawCmdCount == 0` 触发 `clearTransparent: true` 透明清屏，断言零旧帧像素残留）。
- `Tools/check_external_project.py` 步骤 `[1/10]`、`[2/10]`、`[7e/10]` 在仓库外仅凭只读 Engine SDK 校验 `sdk/packages/RuntimeUI/resources/Shaders/RuntimeUi.slang` 与 `sdk/docs/{SDK-Quickstart.md,project-rendering.md,RuntimeUI.md}` 落位（无未分发 `Ecs.md`）、未选包零污染，以及 `UiProbe`（`--template 2d --packages RuntimeUI`）在 Vulkan 与 D3D12 `CascadedPlayer.exe` 下的首帧场景与中文 HUD 像素、滑块拖动回写、`BlocksGameplayInput` 玩法输入隔离、按钮重置、销毁重建单次触发、`960×540` Resize 再交互与只读 SDK 零写入不变式。

```powershell
python Test/RuntimeUI/build_gpu_fixture.py --build-dir out/build/x64-relWithDebugInfo
out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe --backend vulkan --test TestRuntimeUiGpu --headless 1
out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe --backend d3d12 --test TestRuntimeUiGpu --headless 1
python -O -B Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo
python -O -B Tools/check_external_project.py --build-dir out/build/x64-debug
```

### 编辑器零手改 JSON 关卡搭建闭环回归（`ED-09`）

- **托管单测与数学对拍**：`Test/GameInputTests`（`EditorLevelAuthoringTests`）覆盖 `SceneParentLinks` 三键历史场景迁移与冲突双别名拒绝、删除 `"ParentId"` 父实体原子清理与撤销、`SceneTransformMath` 复合变换与非均匀缩放+旋转剪切残差拒绝、`ReparentDeltaOp` / `CameraDeltaOp` / `MeshRendererDeltaOp` 增量撤销与连续编辑合并、`ComponentInspector` `transform.parent` 专用路由防绕过造环、`SceneInstancing` 全引用闭包提取撤销/写盘失败回滚/跨实例外链拦截、迭代式树形 Hierarchy（深链/断链/环/搜索折叠恢复）、`EditorConsoleLog` 并发/512 有界/2048 截断/`"0 errors"` 防误判/折叠恢复与 `ViewportSnapSettings` `Preview`/`Game` 隔离；`Test/Math3DTests` 覆盖 `TransformGizmo3D` 增量步进量化（非对齐起点、负缩放符号与下限保护、非正/`NaN` 禁用）以及 `SceneTransformMath` 与 `Packages/Math3D`（`Space3D`/`TransformHierarchy3D`）的直接数值对拍。
- **跨 FFI、字形覆盖与双门禁**：`TestImGuiBinding`（双配置双后端）跨 FFI 注入真实鼠标拖拽验证 4 个新 `IImGui` 拖放/缩进原语（UTF-8 中文与空载荷投递读回、非法 `payloadType` 拒收及 `Indent(12)` 位移）；`Tools/check_project_manager.py` 扩展校验 363 个唯一中文 UI/诊断字形与 `⚠` 符号全覆盖；`Tools/check_game_modules.py --component-inspector`（双后端）验证 Inspector 组件实时编辑与像素坐标零回归；`Tools/check_editor_launcher.py` 双配置静默门禁核对稳态日志 `< 256 B/帧`，`--interactive` 双后端真桌面门禁验证工具栏吸附开关、Console 折叠/清空、Hierarchy 折叠及 Inspector `保持世界位姿` 交互。

```powershell
dotnet run --project Test/Math3DTests/Math3DTests.csproj -p:NuGetAudit=false
dotnet run --project Test/GameInputTests/GameInputTests.csproj -p:NuGetAudit=false
python -O -B Tools/check_project_manager.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe
python Tools/check_game_modules.py --backend vulkan --build-dir out/build/x64-relWithDebugInfo --component-inspector
python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe
python Tools/check_editor_launcher.py --exe out/build/x64-relWithDebugInfo/bin/CascadedEditor.exe --interactive
```

### 源-产强绑定清单、无源只读直通与可插拔 DDC 产物缓存回归（`ASSET-06`）

- **托管单测（`Test/GameInputTests` → `AssetArtifactCacheTests`）**：覆盖 `AssetArtifactManifest`（schemaVersion=1、UTF-8 码点序与非 BMP 排序、确定性 `importHash` 与 Python 逐字节对齐、所有权白名单硬拒绝 `.scene`/`.mat`/`.cue`/`.rml`/`.shlib`、符号链接/大小写重复/`E_ARTIFACT_GUID_MISMATCH` 与后补 `.meta` 复用清单 GUID）、`ArtifactCacheConfig`（环境变量优先级、`E_INSECURE_CACHE_CONFIG` 拒明文凭据与源/资产/SDK 逃逸）、`FileSystemArtifactCache` / `CompositeArtifactCache`（L1 坏块隔离回退 L2 并回填）/ 真实 `HttpArtifactCache` + `Tools/artifact_cache_server.py`（401/409/403/413、禁 3xx 重定向泄露 Token、强制预期哈希流式验签、离线降级）、`AssetIdentityIndex.BuildForProject` + `SceneCodec.ResolveAssetReferences`（移动后旧路径失效仍按 `ResolvedByGuid` 内存加载且不写盘）、`EditorAssetReimporter` 状态机（无源启动自动水合且不建空 `CAResources/`、手工修改保护、DDC 读穿跳过本地重导、版本/平台失效、`IsDeterministicForSharedCache=false`、实时删除清理产物+清单防重启复活、Play 期恢复中止、`fullRescan` 稀疏不误删、`CancelGenerationAndWait`）、后端 `AssetAuthoring` 无源只读产物及祖先目录写拦截、三端协议 `reimport-artifact`/`sync-artifact` 与 `ArtifactDisplayProvider`（`product-missing` 合法 `exists: false` vs 未登记路径 `E_ASSET_DETAILS`）。
- **Python 工具链与真实 HTTP DDC 端到端**：`Tools/test_check_assets.py`、`Tools/test_artifact_cache_tools.py`、`Tools/test_export_freeze.py` 及 `Tools/check_external_project.py` 步骤 `[7f/10]` 验证外部工程经 `CascadedEditor.exe --import-artifacts --push-cache` 真实 C# 导入 `.tex`/`.mesh`/`.aud` + `AssetArtifacts.json` 并推送本地 HTTP DDC → 构造旧路径+有效 GUID 场景与 `.cue` → 删除 `CAResources/` 与受管产物并清空 L1 → 实测 CLI `sync-artifacts --pull-only`、`check_assets.py --verify-artifact-hashes`、真实 `CascadedEditor.exe` 双后端启动自动水合与无源加载、`export_standalone.py` 零清单/路径固化与双后端 `CascadedPlayer.exe` 真实渲染，以及只读 Engine SDK 零写入不变式。

```powershell
dotnet run --project Test/GameInputTests/GameInputTests.csproj -p:NuGetAudit=false
dotnet run --project Test/Audio/AudioPackageTests/AudioPackageTests.csproj -p:NuGetAudit=false
python -O -B Tools/test_check_assets.py
python -O -B Tools/test_artifact_cache_tools.py
python -O -B Tools/test_export_freeze.py
python -O -B Tools/check_external_project.py --build-dir out/build/x64-relWithDebugInfo
python -O -B Tools/check_external_project.py --build-dir out/build/x64-debug
```
