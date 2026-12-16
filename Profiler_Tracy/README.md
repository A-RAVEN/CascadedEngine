# Tracy 性能采集

`Profiler_Tracy` 将 `ProfilerRuntime` 的原生事件送给 Tracy v0.12.2。支持同步区间、消息、数值曲线、线程名和帧标记，公开能力位省略 `Async`。客户端按需采集并监听本机回环接口，关闭局域网发现广播和源码内容传输。轨迹中的源位置仍可含文件路径。

## 构建与回退

在仓库根目录运行以下命令，构建 Tracy 后端、示例和渲染测试素材。

```powershell
.\build.bat --config RelWithDebInfo --with-tracy --render-fixtures
```

`--with-tracy` 打开 CMake 选项 `CA_WITH_TRACY`，并按校验摘要下载客户端源码。默认构建省略它。带有后端的 `ProfilerTrace.exe` 与 `GPUBackendTester.exe` 在 `CASCADED_PROFILER=Tracy` 时才启动客户端。设置 `CASCADED_TRACY_WAIT=1` 时，宿主最多等待 15 秒建立连接，再开启运行时。选了当前构建中不可用的后端会打印诊断并停用采集。显式等待连接超时会让测试宿主退出并报告失败。

清除采集环境变量后重跑即可比较停采。若要移除 Tracy 构建依赖，重跑构建时省略 `--with-tracy`，并允许更新 CMake 配置。

```powershell
Remove-Item -Path Env:CASCADED_PROFILER, Env:CASCADED_TRACY_WAIT -ErrorAction SilentlyContinue
.\out\build\x64-relWithDebugInfo\bin\ProfilerTrace.exe
```

## 手动采集并读取

将 `wolfpld/tracy` 的 v0.12.2 Windows 发行包 `windows-0.12.2.zip` 解压至 `tmp/tracy/bin`，其中包含 `tracy-capture.exe`、`tracy-csvexport.exe` 和 `tracy-profiler.exe`。Windows 归档的 SHA256 为 `2c08cc57752007824c1b83e274d2a075d6f1ab4e1184c6ffb265c695aae1618f`。可用 `Get-FileHash` 校验下载文件。

1. 在两个终端中切到仓库根目录。第一个终端启动测试程序，它会等待采集器连接。

   ```powershell
   $env:CASCADED_PROFILER = 'Tracy'
   $env:CASCADED_TRACY_WAIT = '1'
   $env:TRACY_PORT = '8086'
   .\out\build\x64-relWithDebugInfo\bin\ProfilerTrace.exe
   ```

2. 在 15 秒内从第二个终端连接。采集程序结束并写出文件后再读取轨迹。重跑时使用新的文件名。

   ```powershell
   .\tmp\tracy\bin\tracy-capture.exe -a 127.0.0.1 -p 8086 -o .\tmp\tracy\cpu-demo.tracy
   ```

3. 导出逐次区间、数值和消息，或在同版 GUI 中查看线程及帧轨道。

   ```powershell
   .\tmp\tracy\bin\tracy-csvexport.exe -u .\tmp\tracy\cpu-demo.tracy
   .\tmp\tracy\bin\tracy-csvexport.exe -u -p .\tmp\tracy\cpu-demo.tracy
   .\tmp\tracy\bin\tracy-csvexport.exe -m .\tmp\tracy\cpu-demo.tracy
   .\tmp\tracy\bin\tracy-profiler.exe .\tmp\tracy\cpu-demo.tracy
   ```

在轨迹中查找主线程的 `Trace.Root`、`Trace.Message`、值为 `42` 的 `Trace.Count` 和 `Trace.Frame`。`Trace Worker` 线程应含 `Trace.Worker` 内嵌 `Trace.Child`。`ProfilerTrace.exe` 还会输出采样耗时、校验值、进程私有字节、线程数、后端选择和连接状态。

要采集 Mesh3D 离屏用例，在第一个终端保留以上 Tracy 变量，再运行以下命令。分别用 `vulkan`、`d3d12` 和不同轨迹文件名完成两次采集。

```powershell
$env:CASCADED_TEST_VIEWPORT_PROJECT = 'Mesh3D'
$env:CASCADED_SUBMISSION_PROBE = 'on'
.\out\build\x64-relWithDebugInfo\bin\GPUBackendTester.exe --test TestViewportGraphs --backend vulkan
```

离屏轨迹可查看 `Viewport.Tick`、`Viewport.Frame` 计数及图编译、资源、录制和提交等 CPU 区间。设置 `CASCADED_SUBMISSION_WINDOW=1` 可走真实窗口路径并观察呈现阶段。`CASCADED_SUBMISSION_PROBE=on` 同时采集测试探针的阶段数据。Vulkan 的 NVTX 注释由具备 NVTX 支持的测试构建单独开启，使用 `CASCADED_NSIGHT=1`。

## 在宿主中接入

宿主链接静态目标 `Profiler_Tracy` 与 `ProfilerRuntime`，并包含 `<Profiler/Tracy.h>`。选择 `Tracy` 时，在启动插桩线程前调用 `caprof::StartTracy()`。先用 `CA_ADD_MODULE(registry, Profiler_Tracy)` 注册 Tracy 工厂，再注册运行时和依赖模块。链接模块后，用 `GetInstance<caprof::IBackend>("Tracy")` 取得候选，并向取得的 `caprof::IRuntime` 调用 `Start("Tracy", candidates)`。各参与模块按通用运行时协议绑定。`caprof::TracyConnected()` 可查询采集器连接。

停采时先调用运行时的 `Stop()`，完成活动并加入工作线程，确认 `Drain(timeoutMs)` 返回零后释放模块。最后调用 `caprof::StopTracy()`，它等待客户端线程停止后再释放已缓存的源位置。收集器可在客户端存活期间重连，运行时也可在排空后开启新代际。`StopTracy()` 结束该进程的 Tracy 客户端生命周期。

## 源文件更新与自然退出

Tracy 0.12.2 的采集器可能请求缺失或晚于宿主构建时间的源文件。当前配置关闭调用栈，没有线程消费符号队列。构建时仅为此配置生成客户端兼容修改，连接线程直接按请求 ID 回复 `AckSourceCodeNotAvailable` 并释放查询缓冲。客户端不读取或传送被请求的文件。采集器仍可在自己的机器上缓存有效旧文件，分享轨迹前应检查内容。

运行 `python -B Tools/check_tracy_shutdown.py --editor`，预期依次得到 `PASS older`、`PASS missing`、`PASS newer`、`PASS editor` 和各组耗时。无需设置采集结束时间。升级依赖时先检查上游 QueueSourceCodeQuery 的处理逻辑，再用这四组复测，确认上游可以独立处理后移除构建补丁。
