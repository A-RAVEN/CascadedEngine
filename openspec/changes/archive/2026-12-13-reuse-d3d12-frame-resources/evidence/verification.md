# G1 验证记录

2026-12-13，Ryzen 9 7945HX、RTX 4070 Laptop GPU。基线 f42bc1c，候选为本归档提交。两边均用相同构建配置，在同机按先基线、再候选执行。每组内交替开关探针。测试未锁频，跨轮 Tick 差异包含调度与驱动噪声。

## 复跑

~~~powershell
# 基线
.\build.bat --config RelWithDebInfo --render-fixtures
python Tools/profile_graph_submission.py --backend d3d12 --output tmp/g1-before
# 切换到 G1 后
.\build.bat --config RelWithDebInfo --render-fixtures
python Tools/profile_graph_submission.py --backend d3d12 --output tmp/g1-after
$exe = 'out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe'
$env:CASCADED_VERIFY_FRAME_UPLOADS = '1'
try {
    foreach ($case in 'TestComputeBuffer','TestDoublePass','TestTriangleWithImageBuffer','TestTriangleWithConstantColor') {
        & $exe --backend d3d12 --suite quiet --test $case --headless 24 --capture 22 --report "tmp/$case.json"
        if ($LASTEXITCODE) { throw $case }
        if ($case -eq 'TestComputeBuffer') { Get-Content test_output/TestComputeBuffer.log }
    }
    & $exe --backend d3d12 --test TestGPUTiming --headless 24 --report tmp/TestGPUTiming.json
} finally {
    Remove-Item Env:CASCADED_VERIFY_FRAME_UPLOADS
}
~~~

## 验证口径

- before 与 after 分别保存二进制哈希、原始时间区间、分阶段调用、稳定帧与首帧、尺寸变化、独立审计帧和相邻探针对照。可用 profile_graph_submission.py --summarize-only --output 加任一目录副本复算。summary.csv 时间单位为纳秒。配对比较按工程、表面、轮次和探针模式匹配。
- 每轮 3 个工程、2 种表面、每组各 3 个进程开关探针，每进程 31 个稳定样本。窗口和离屏均验证像素、提交与呈现。确认所有组图数量、外层等待和回读哈希与基线相同。
- TestComputeBuffer 触发三轮各 35 次写入，包含 65,536 与 65,540 字节及同槽多次超量申请。105 份全量回读均匹配。24 帧异步计算到绘制触发 24 次跨队列等待。另验证纹理、常量颜色、双 Pass 及 GPU 计时。未注入真实设备故障。
- 每帧槽最多保留 2 MiB 上传数据容量，超量和超大块随槽完成后释放。已部分提交但未取得双队列信号的槽会拒绝后续复用。遇到内容污染、验证层错误或长时间运行出现异常时，回退本提交，恢复 f42bc1c 的每图围栏与临时分配策略。

## 结论

主矩阵中六组 Tick 中位数下降约 17%–32%。常规提交的围栏重建从每图一次降为零。TwoPass2D 窗口重置中位数从 1.289 降到 0.292 ms，录制从 2.427 降到 0.618 ms。Mesh3D 窗口重置从 0.805 到 0.840 ms，仍包含别名资源释放，不能承诺每阶段都下降。

Clear 窗口关闭探针的 P95 从 4.278 上升到 6.343 ms。追加 --surface window --project Clear --output tmp/g1-clear 的三进程复测得到中位数 2.391 ms、P95 7.490 ms（clear-repeat）。开探针时外层 idle P95 在三轮依次为 1.476、5.339 和 5.230 ms，第一轮改后重置 P95 从 0.522 降至 0.237 ms，录制从 1.063 降至 0.828 ms。额外尾延迟主要出现在外层等待，现有对照不足以区分呈现节奏与调度变化。保留 G1，单独跟踪窗口长尾，不把该组写作稳定提速。
