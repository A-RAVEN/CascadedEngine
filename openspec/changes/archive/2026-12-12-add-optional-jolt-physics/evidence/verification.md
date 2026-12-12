# 可选 Jolt 与原生 worker 验收

2026-12-12，Windows x64，MSVC 19.44，.NET 8，Jolt 5.2.0。游戏通过项目引用引入 `Packages/Jolt/Cascaded.Jolt.csproj`，宿主只提供通用 worker 能力。可运行的游戏代码见 [Game.cs](../../../../Test/Jolt/Fixture/CAResources/Game.cs)。

## 构建与复现

在仓库根目录的 VS x64 Developer PowerShell 中运行。Jolt 的独立构建默认获取 v5.2.0。本次复用了本地同版本源码，配置时额外传入 `-DFETCHCONTENT_SOURCE_DIR_JOLTPHYSICS=<Jolt 源码绝对路径>`。游戏工程从 `out/jolt` 取原生 DLL，可用 `JoltNativeDir` 覆盖。

```powershell
.\build.bat --config Debug --offline-fetch --render-fixtures
cmake --build out/build/x64-debug --target WorkerTestHost
cmake --preset x64-relWithDebugInfo -DFETCHCONTENT_UPDATES_DISCONNECTED=ON
cmake --build out/build/x64-relWithDebugInfo --target WorkerTestHost
cmake -S Packages/Jolt -B out/jolt -G Ninja -DCMAKE_BUILD_TYPE=Release -DCA_JOLT_TESTS=ON
cmake --build out/jolt --target CascadedJoltNative JoltWorkerTests
dotnet build Test/Jolt/Fixture/Scripting/Game/Cascaded.Game.csproj -o out/jolt/fixture -p:NuGetAudit=false
dotnet run --project Test/Jolt/Managed -p:NuGetAudit=false -- out/build/x64-debug/bin/WorkerTestHost.dll out/jolt/fixture/GameScripts.dll Test/Jolt/Fixture/CAResources
python Tools/check_task_scheduler.py
dotnet run --project Test/GameInputTests -p:NuGetAudit=false -- --script-compiler
Push-Location out/build/x64-relWithDebugInfo/bin
try { & ..\..\..\jolt\JoltWorkerTests.exe WorkerTestHost.dll } finally { Pop-Location }
```

`WorkerTestHost` 是显式构建的 CPU 夹具，编入引擎的 ThreadManager 实现并启用发布故障注入。外部消费者仅使用 C 头和宿主提供的表。以下命令在真实 CSharpHost 下运行同一工程。

```powershell
$tester = (Resolve-Path out/build/x64-debug/bin/GPUBackendTester.exe).Path
& $tester --suite quiet --backend vulkan --test TestScriptHost --headless 3
$env:CASCADED_GAME_ASSEMBLY = (Resolve-Path out/jolt/fixture/GameScripts.dll).Path
try { & $tester --suite quiet --backend vulkan --test TestScriptHost --headless 3 }
finally { Remove-Item Env:CASCADED_GAME_ASSEMBLY }
$env:CASCADED_RELOAD_ACCEPTANCE = '1'
try { & $tester --test TestEditorAgentControl --backend vulkan --headless 10 --report tmp/jolt-editor-debug.json }
finally { Remove-Item Env:CASCADED_RELOAD_ACCEPTANCE }
```

## 结果

- 最终在已配置的 x64-debug 目录运行 `.\build.bat --config Debug --offline-fetch --no-configure`，返回 0，输出 `BUILD SUCCESSFUL`。默认游戏和 Jolt 游戏的 TestScriptHost 均通过。两次启动时均有 mimalloc-redirect 晚于 ucrtbase.dll 初始化的诊断。

- 独立目录 `out/build/physics-off` 从空目录配置，设置 `GIT_ALLOW_PROTOCOL=file` 和 `FETCHCONTENT_FULLY_DISCONNECTED=ON`，用 CPM 的本地源码覆盖提供其余依赖。DirectXTex 的编译脚本要求构建目录下有对应的源码路径，使用目录联接提供本地源码。默认目标和托管工程构建通过，Ninja 构建图、编译清单及 bin 内均无 Jolt。空物理依赖和启用包的两次 TestScriptHost 报告均为 pass。
- 真实宿主完成注入、OnEngineReady、OnStart 和两次 Tick。无窗口工程模拟 240 步，每步 1/60 秒，盒子中心高度从 5 落到 0.47999972，目标 0.5，容差 0.03。
- 无效 ABI 版本、短表、缺失入口与构造失败清理通过。线程归属覆盖本池、其他池、控制线程和外部线程。发布前注入失败后弱引用失效，后续等待未重放回调。先执行后返回、关闭与提交竞争及独立作用域收尾均通过。
- 连续两轮试玩复用长期世界，按轮登记的临时世界在结束后拒绝使用。真实 GameScriptCompiler 在试玩期间保留编译结果。测试分别启动失败候选、继续旧版和重试成功候选。测试在第一次成功投递处暂停活动 Step，两次并发回收均等待恢复，回收后拒绝新 Step。三个退休加载上下文均已回收。
- 12 个调度器回归用例全部通过。GameInputTests 的编译器失败与重试、连续保存、改名、删除、停止编译、试玩快照及输入回归通过。
- Vulkan 下的 TestEditorAgentControl 开启脚本重载验收后通过，耗时 156.683 秒。日志确认旧上下文回收、资源回调、延迟激活和未保存文档保留，检查值为 `15,1,73,False,0`。隔离目录的两次尝试分别因缺少 editor-web、等待脚本任务状态超时而失败。最终在含完整前端资源的 x64-debug 构建目录单独运行通过，未修改超时或跳过检查。

## 共享池负载

优化版 WorkerTestHost 使用 RelWithDebInfo，Jolt 与原生测试程序使用 Release。单 worker 在同一回调内连续运行 4096 个活跃步，在 30 秒超时内就地执行 69632 个 job，队列及 barrier 执行数均为零，存活峰值 17，剩余 0，最终高度 0.5，与单线程基准一致。限制待投递数为 8，拒绝第三次提交并延迟其余回调 256 步，共 5632 个 job，其中 5624 个就地执行，8 个由 barrier 等待者执行，队列有效执行数为零，存活峰值 30。8 个迟到回调全部空跑，实测有效并发度为零。

并发探针运行 40 步，4 个引擎后台 worker 出现有效计算重叠，独立作用域完成 40 项工作。1400 个 job 中 992 个由队列执行，408 个由 barrier 等待者执行，就地执行 0 个，队列空跑比例为 29.14%。另一次关闭探针的采样使用相同的 2048 个动态盒子、一个静态地面、固定 1/60 秒、预热 25 步并采集 150 步。并行路径均使用 4 个后台线程及步进调用者。

| 执行方式 | 步进中位数 | P95 |
| --- | ---: | ---: |
| Jolt 单线程 | 4.6338 ms | 6.1279 ms |
| 引擎共享池 | 1.6889 ms | 2.2141 ms |
| Jolt 自带池 | 2.0015 ms | 2.3911 ms |

本轮所有刚体的最终位置最大差值为 0，验收阈值 0.001。共享池在此负载下获得并行收益。迟到回调仍有投递与引用回收成本，当前数据不足以确定其独立耗时或推断其他场景的性能排序。
