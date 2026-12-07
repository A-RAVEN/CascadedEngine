# 双后端静默回归验收（2026-12-07）

Windows x64 Debug，实际 Vulkan 和 D3D12。默认回归从测试进程恢复执行前开始记录所属进程树的顶层窗口显示和前台事件。桌面套件在交互桌面单独运行。

| 验收 | Vulkan | D3D12 |
| --- | --- | --- |
| 默认 Python 入口 | 13/13，显示 0，前台激活 0 | 13/13，显示 0，前台激活 0 |
| 直接运行 tester 整个 quiet 套件 | 13/13 | 13/13 |
| Python desktop 入口 | 18/18 | 18/18 |
| 网格夹具只留下首面 | 用例失败，退出 1 | 用例失败，退出 1 |

- 默认入口报告位于 `tmp/gpu-regression-5km6zanx/{vulkan,d3d12}/`，桌面报告位于 `tmp/gpu-regression-xicw27tb/{vulkan,d3d12}/`。按名字核对，两套报告的并集覆盖旧常规序列全部 22 项及独立网格用例。原常规顺序与提交 `cabae24` 的执行清单一致，按名分派的 44 项均能列举。[用例对照](coverage.md)
- 原生绘制测试在最终离屏附件读回图像，并核对绘制产生了区别于背景的像素。C# 场景测试从原生图读取实际附件并核对两实例的四个面内样点和一个背景点。重开后读数 `size=320x240 pass=1 present=0 vertices=15 meshReads=1`，关闭后 `graph=0 capture=0`。两个后端的首面反例均报 `wrong pixel: right instance second face`。完整 Python 默认入口的反例返回 1，`tmp/gpu-regression-9us5e_5g/{vulkan,d3d12}/results.json` 各保留 13 条本轮记录，最后一条均为该网格断言失败。
- 桌面测试保留原生呈现与焦点相关路径。编辑器调整窗口至 900×560 后在呈现前读回 backbuffer，Vulkan 为 BGRA 字节 `(0,0,255,255)`，D3D12 为 RGBA 字节 `(255,0,0,255)`，均为红色。
- 监督器的 5 项测试覆盖缺项、重复、失败报告、进程树超时、共享日志预算及窗口事件。立即销毁的 1×1 子进程窗口触发 `window-show pid=…`，对隐藏夹具发送前台事件可触发 `window-foreground pid=…`，另一个进程树的同类弹窗可正常通过。子进程立即退出的显示事件额外复跑 5 次，5 次均捕获。
- 选例冲突在 GPU 初始化前返回 1。Debug 构建输出 `BUILD SUCCESSFUL`。CoreTests 返回 0，26 行 PASSED。

## 复跑

仓库根目录运行。显式 desktop 命令会显示实际窗口。

```powershell
.\build.bat --config Debug --no-configure
python Tools/check_gpu_regression.py
python Tools/run_gpu_regression.py
python Tools/run_gpu_regression.py --suite desktop
.\out\build\x64-debug\bin\CoreTests.exe

$tester = '.\out\build\x64-debug\bin\GPUBackendTester.exe'
& $tester --list --suite quiet
& $tester --list --suite desktop
& $tester --suite quiet --test TestCSharpWindow
& $tester --suite quiet --show-window-seconds 1

$env:CASCADED_MESH_FIRST_FACE_ONLY = '1'
try { python Tools/run_gpu_regression.py } finally { Remove-Item Env:CASCADED_MESH_FIRST_FACE_ONLY }
```

## Review Log

两套入口共用用例登记和双后端执行器。旧序列及断言的去向已逐项对账，首面反例验证静默入口能暴露几何错误，子进程夹具验证窗口观测能报错。场景关闭、调换渲染目标和宿主退出按图、纹理、后端的所有权顺序释放资源。
