# 原生图录制与执行验收

2026-12-13，Windows x64 Debug。测试器使用工程 Slang 导入流程。双入口模块放在独立夹具目录，运行 TestGraphKernels 时与只画红色的光栅着色器一起挂载，不改变默认工程库及资产浏览器模块计数。

## 复跑

在仓库根目录运行。修复前的三个新用例都在危险的 GPU 提交之前返回失败。

```powershell
.\build.bat --config Debug --render-fixtures
if ($LASTEXITCODE) { throw 'build failed' }
$tester = '.\out\build\x64-debug\bin\GPUBackendTester.exe'
foreach ($gpu in 'vulkan','d3d12') {
    foreach ($case in 'TestGraphRecording','TestGraphKernels','TestGraphTransfers','TestEmptyGPUGraph','TestComputeBuffer') {
        $extra = if ($case -eq 'TestComputeBuffer') { '--suite','quiet' } else { @() }
        python -c "import subprocess,sys; subprocess.run(sys.argv[1:], timeout=90, check=True)" $tester --backend $gpu --test $case --headless 1 --report "tmp/$gpu-$case.json" @extra
        if ($LASTEXITCODE) { throw "$gpu $case failed" }
    }
}
```

## 缺陷复现

第一轮构建保留原生实现，仅增加判据。两个后端的测试进程在三个用例中均返回 1。报告中的错误如下。

| 用例 | Vulkan 与 D3D12 共同结果 |
| --- | --- |
| TestGraphRecording | `Graph recording mismatch: member dimensions kernel names parameter blocks transfer indices` |
| TestGraphKernels | `Missing dispatch parameters` |
| TestGraphTransfers | `Missing second transfer` |

## 修复后结果

合并构建返回 `BUILD SUCCESSFUL`，耗时 548.4 秒。以下为报告中的用例耗时（毫秒），不含进程启动和着色器导入。十个进程均返回 0，报告状态为 `pass`。

| 用例 | Vulkan | D3D12 |
| --- | ---: | ---: |
| TestGraphRecording | 1 | 0 |
| TestGraphKernels | 72 | 65 |
| TestGraphTransfers | 22 | 21 |
| TestEmptyGPUGraph | 188 | 129 |
| TestComputeBuffer | 95 | 92 |

## Review Log

原生记录测试经设备创建两份真实参数块，验证更换或清空输入字典后，两个调度记录分别持有原始引用。成员调用应保存 2、3、5。两段上传的阶段索引应为 0、0、1、0，其中第二段缓冲保留 12 字节目标偏移和原生借用语义。

计算测试使用同一文件里的两个入口，各写三个顶点。左、右入口分别提供 −0.25 与 +0.25 的横坐标，参数块再贡献相同方向的偏移。两张 64×64 图像的红色三角形分别覆盖 (16,32) 和 (48,32)，对侧保持蓝色。只根据文件路径缓存管线会让两次分派使用同一入口，至少一张图在预期位置缺少红色。两后端现在都按请求的入口名选择程序，D3D12 同时按着色器和入口名区分缓存。未指定入口的已有调用继续使用原有默认行为。

传输测试在同一张图中两次上传到相同纹理及缓冲，各自紧接一次采样绘制。红通道来自顶点数据，蓝通道来自采样透明度。第一次必须读回蓝色，第二次必须读回红色。空图用例额外验证首次空提交、后继绘制、纯传输和纯呈现。
