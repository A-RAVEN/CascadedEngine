# 托管数组上传验收

用 Debug 宿主和当前生成的 GPUGraph 函数表做集成测试。用例需要交换链，同时从离屏颜色附件做像素断言。以下 PowerShell 命令在仓库根目录执行，每个后端独立运行一次。

```powershell
foreach ($gpu in 'vulkan','d3d12') {
    & .\out\build\x64-debug\bin\GPUBackendTester.exe --backend $gpu --test TestCSharpTextureSampling --headless 1 --report "test_output/upload-$gpu.json"
    Get-Content "test_output/upload-$gpu.json"
    Select-String test_output/TestCSharpTextureSampling.log -Pattern 'ScheduleData|center='
}
```

## 检查范围

1. 图像和缓冲各自用全新的空图调用一次公开 C# 重载及一次底层函数表，传入 `copy=false`。每次拒绝还要核对原生阶段数仍为零。四张负例图均直接释放，绝不执行。公开方法应抛出参数名为 `copy` 的参数异常，函数表应返回错误码 1010。
2. 单独的记录检查用图像偏移 12 与缓冲偏移 24 录入字节 7、11、13、17。调用返回后清零数组。C++ 从图的存储中取回两条记录，逐项检查目标偏移、长度、复制标志、外部指针为空和四个原始字节。这个图只检查录制结果，不向 GPU 提交非零图像偏移。
3. 像素检查先创建全零纹理，用实际绘制图上传黄色纹素和三角形顶点，清零两份数组，强制执行压缩 GC，最后才提交绘制。顶点归零会导致三角形退化，纹素归零会让中心失去黄色。要求离屏背景蓝色、中心黄色，且四个通道逐一匹配。

## 修复前

原有纹理用例在 Vulkan 和 D3D12 上都通过。加入上述断言、保留原绑定后，两个后端都返回退出码 1。Vulkan 的报告时长为 361 ms，D3D12 为 234 ms，均在首次 Tick 得到下列错误。

```text
E_TEX_HOST_ERROR: Tick(回值 4) 之后 LastError 非空：Tick 抛异常：InvalidOperationException: ScheduleData copy=false rejected without recording 0/4
```

## 修复后

2026-12-13，在非活动 Windows 桌面中运行上述测试，分别使用独立的工作目录。两端报告均为 pass，退出码均为 0。

| 后端 | 用例耗时 | 背景 RGBA | 中心 RGBA | 渲染 Pass | 呈现 |
| --- | ---: | --- | --- | ---: | ---: |
| Vulkan | 442 ms | 0,0,255,255 | 255,255,0,255 | 2 | 1 |
| D3D12 | 260 ms | 0,0,255,255 | 255,255,0,255 | 2 | 1 |

两端日志均包含以下读数。

```text
ScheduleData copy=false rejected 4/4, image offset=12, buffer offset=24, copied bytes matched after GC
```
