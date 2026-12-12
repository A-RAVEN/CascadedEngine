# 托管游戏模块验收

2026-12-12，Windows x64 Debug。在仓库根运行。以下测试使用工作区已有的 Jolt 改动提供的 GameSession.Lifetime。两个纯 C# 测试包均不依赖 Jolt。

## 构建和托管测试

```powershell
.\build.bat --config Debug --render-fixtures
dotnet run --project Test/GameInputTests -c Debug -- --script-compiler
dotnet run --project Test/GameModules/GameModuleTests.csproj --artifacts-path "$PWD/tmp/game-module-tests-run" -p:NuGetAudit=false '-p:MSBuildWarningsAsMessages=MSB3277'
```

构建输出 BUILD SUCCESSFUL。原有脚本编译、试玩快照和输入测试通过。GameModuleTests 三组通过，包括稳定排序、跨入口重复提供、缺失与环路的零工厂调用、会话回收、已退休加载上下文弱引用失效。引用但未登记时加载的测试包数量为零。清空输出并移除两个项目引用后，工程仍能执行 ready、start 和 update。

## 原生宿主和真实编辑器

```powershell
python Tools/check_game_module_shutdown.py --backend vulkan
python Tools/check_game_modules.py --backend vulkan
```

普通运行 3 帧只创建一组实例。采样器主动抛出 `fixture sampler disposal failed`，日志点名 Fixture.Sampler.ISampler，计数器仍释放一次，托管 Shutdown 返回 0。

真实编辑器 TestEditorAgentControl 通过。按运行顺序记录如下，帧数随本机编译时间变化。断言逐帧检查共享实例、计数、事件及未登记契约。

| 操作 | 版本 | 计数器 / 采样器编号 | 更新次数 |
| --- | --- | --- | --- |
| 点击停止 | A | 1 / 1 | 6 |
| 提交缺失计数器的候选，关闭游戏窗口 | A | 2 / 2 | 245 |
| 候选拒绝后重新试玩 | A | 3 / 3 | 6 |
| 采样工厂抛错、返回空值 | A | 4、5 / 未创建 | 0 |
| 故障恢复，试玩中提交 B | A | 6 / 4 | 207 |
| 停止后启用 B | B | 1 / 1 | 6 |

两个失败轮次分别只留下计数器创建、采样失败、计数器释放三条记录。编辑器空闲阶段没有模块事件。回收检查对 A、被拒候选、B 的存活读数依次为 False、False、True。原始事件与报告由脚本写入每次运行打印的独立工作目录。

## 既有回归

下列六次运行均退出 0，JSON 报告均为 pass。编辑器共用端口，按顺序运行。重载用例会主动编译含有 `#error reload-compile-fixture` 的临时脚本，验证旧版可用，再切换到后续有效版本。

```powershell
$tester = 'out/build/x64-debug/bin/GPUBackendTester.exe'
foreach ($gpu in 'vulkan','d3d12') {
    foreach ($test in 'TestProjectRenderPipelines','TestEditorAgentControl') {
        & $tester --backend $gpu --test $test --headless 10 --report "tmp/modules-$gpu-$test.json"
    }
    $env:CASCADED_RELOAD_ACCEPTANCE = '1'
    try {
        & $tester --backend $gpu --test TestEditorAgentControl --headless 10 --report "tmp/modules-$gpu-reload.json"
    } finally {
        Remove-Item Env:CASCADED_RELOAD_ACCEPTANCE
    }
}
```
