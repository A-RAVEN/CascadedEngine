# 编辑器内重编译验收

2026-12-11，Windows x64 Debug。下列 PowerShell 命令从仓库根运行。编辑器验收会创建隔离的游戏工程，启动编辑器和试玩窗口，操作 Inspector，并修改临时工程中的真实 C# 文件。一次只运行一个编辑器验收进程。

```powershell
.\build.bat --config Debug
dotnet run --project Test/GameInputTests -c Debug -- --script-compiler
$tester = (Resolve-Path out/build/x64-debug/bin/GPUBackendTester.exe).Path
$env:CASCADED_RELOAD_ACCEPTANCE = '1'
foreach ($backend in 'vulkan','d3d12') {
    $report = "tmp/reload-$backend.json"
    & $tester --test TestEditorAgentControl --backend $backend --headless 10 --report $report
    if ($LASTEXITCODE -ne 0) { throw "$backend 进程退出码 $LASTEXITCODE" }
    if ((Get-Content $report -Raw | ConvertFrom-Json).status -ne 'pass') { throw "$backend 验收失败" }
}
Remove-Item Env:CASCADED_RELOAD_ACCEPTANCE
& $tester --test TestGeneratedAssetCodecs --backend d3d12 --headless 10 --report tmp/asset-codecs.json
& $tester --test TestUnifiedContentModel --backend d3d12 --headless 10 --report tmp/unified-content.json
```

| 验证项 | 观察结果 |
| --- | --- |
| 后台构建 | 缺 SDK 时显示诊断。首轮构建被阻塞期间连续保存、新增、改名和删除，最终只有最新修订生效。关闭会话后，嵌套编译子进程已退出。 |
| 试玩边界 | 从未保存的 X = −0.75 开始，速度 1 得到 0.25。试玩中先后保存速度 2 和 3，当前实例继续使用速度 1。停止时旧 worker 的提交被拒绝，下一轮从同一位置走到 2.25。关闭原生游戏窗后再运行也使用已编译的新版。 |
| 编辑现场 | 试玩和多轮重载保留选中实体 UUID、脏标记、场景源文件和产物字节。保存的视口像素与重载前一致。 |
| 失败恢复 | 源码编译失败显示 `Speed.cs(1,8): error CS1029`。原生工厂已占用的 ID、资源版本 1 无法解码为版本 2、以及 `ReloadProbe.OnStart` 抛异常均拒绝切换。资源诊断包含 `reload-settings.json`，原生注册和旧玩法仍可使用。 |
| 资源与卸载 | 独立进程经历十次成功的玩法版本替换后，启动版本、成功版本和三份失败候选共 15 个上下文中仅当前 1 个存活。每轮通过原生反向序列化读到未保存的 73，工厂和资源句柄的保活计数各为 1，每次序列化提交 1 次。显式调用 SaveAll 前资源文件不存在，落盘后用 AssetDatabase.Load 重新读取仍为 73。失败候选创建的条目消失，待取队列为 0。 |
| 普通宿主 | `TestUnifiedContentModel`、`TestGeneratedAssetCodecs` 均通过。另从一份省略 `GameScripts.dll` 的隔离 bin 启动前者，宿主日志点名缺失文件，托管 Boot 返回 6，进程退出码为 3。 |
| 构建 | `build.bat --config Debug` 输出 `BUILD SUCCESSFUL`。绑定审计覆盖 18 个接口、161 条方法。 |

首次验收中，两个后端均在写出成功报告后退出崩溃。03:09:43 的 Windows 转储将异常定位到渲染调度器的线程局部析构，此时负责销毁调度器的线程管理器模块已经卸载。宿主现于托管回调排空后释放各提交线程的调度器。复跑命令同时检查用例报告和进程退出码。修复后 Vulkan（PID 62372，107.709 秒）和 D3D12（PID 35140，121.067 秒）的用例报告均为 pass，等待各自进程终止后读取的 Windows 退出码均为 0。两轮的回收探针读数均为 `15,1,73,False,0`。

编辑器的 Console 显示当前生效修订和最新编译状态。测试读数在运行目录的 `test_output/TestEditorAgentControl_editor.txt`，键名为 `script_compile_status`。修订号按文件系统通知递增，各次运行的具体数字可以不同。
