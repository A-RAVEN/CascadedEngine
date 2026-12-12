# 可选 ECS 原型验收

2026-12-12，Windows x64。原生宿主使用 Debug，独立托管测试使用 Release。工作区包含已归档的托管游戏模块和原生 worker 接口，ECS 不依赖 Jolt。

## 构建与独立测试

```powershell
.\build.bat --config Debug --render-fixtures
dotnet run --project Test/EcsCore -c Release
dotnet run --project Test/EcsGame -c Release
dotnet run --project Test/EcsBenchmark -c Release -- out/build/x64-debug/bin/WorkerTestHost.dll --verify-only
dotnet run --project Test/GameModules -c Debug --artifacts-path "$PWD/tmp/ecs-module-tests" -p:NuGetAudit=false
```

项目构建输出 BUILD SUCCESSFUL。WorkerTestHost 使用工作区已有的原生测试库，首次构建方法见[测试说明](../../../../../docs/testing.md#可选-ecs)。空工程和 ECS 工程独立构建，ECS 不加入默认游戏依赖。

| 测试 | 结果 |
| --- | --- |
| EcsCore | 4 组通过。固定种子 3,000 步与字典模型对照，覆盖槽位复用、末行移位、无效句柄、双向交集、回调内非法写入和异常恢复 |
| EcsGame | 通过。两轮会话各创建一次 World。位置从 1 移到 2，同名对象保持在 −1。反序创建、列表重排后 UUID 映射有效。编辑文档序列化字节未变 |
| EcsBenchmark | 三种规模与三种负载均通过。按输入实体逐轴比较位置，容差 1e-5。速度值与组件存在性精确匹配 |
| GameModuleTests | 3 组通过。依赖排序、错误回收、跨包引用、脚本编译推迟、旧上下文回收和清洁移除均通过 |

并行测试让一个原生 worker 在首个分块等待，确认另一个分块已经计算后再触发故障。速度改写、销毁复用、场景结束再激活、取消、单块抛错，以及计算完成后的取消和场景结束共七种情况均为零写入。通过比较提交前后的世界修订号和位置检测部分提交。每个世界有且只有一个分块推进器。

## 真实编辑器与兼容性

```powershell
foreach ($gpu in 'vulkan','d3d12') {
    python Tools/check_ecs_optional.py --backend $gpu
    python Tools/check_game_modules.py --backend $gpu --ecs
}
$tester = 'out/build/x64-debug/bin/GPUBackendTester.exe'
& $tester --backend vulkan --test TestEditorAgentControl --headless 10 --report tmp/ecs-vulkan-TestEditorAgentControl.json
$env:CASCADED_RELOAD_ACCEPTANCE = '1'
try {
    & $tester --backend vulkan --test TestEditorAgentControl --headless 10 --report tmp/ecs-vulkan-reload.json
} finally {
    Remove-Item Env:CASCADED_RELOAD_ACCEPTANCE
}
```

空工程均没有 ECS 依赖，ready、start、update 的调用次数分别为 1、1、2。Vulkan 既有试玩与连续重载用例 JSON 均为 pass。

专项测试把示例脚本和场景放入独立的模块测试工程。每轮开始检查初值和空世界，脚本执行后检查投影与 ECS 数据，停止后检查销毁。两后端的 modules.ecs 都记录了四轮 A 和一轮 B 的 start、moved、disposed，场景文件逐字节不变。数据验收不依赖场景画面。

| 后端 | 点击停止 | 关窗 | 候选失败后试玩 | 故障恢复 | 新版 B |
| --- | ---: | ---: | ---: | ---: | ---: |
| Vulkan 更新次数 | 6 | 196 | 6 | 168 | 6 |
| D3D12 更新次数 | 6 | 104 | 6 | 104 | 6 |

帧数取决于编译时间。两次故障创建分别抛错和返回空值，均未进入有效试玩。专项验收脚本在启动时打印对应日志目录。

[基准方法与结果](benchmark.md)
