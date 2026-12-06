# 正式脚本任务接口验收

提案基线为 `16a64e2`。Windows / VS 2022 / Debug，使用项目现有 ThreadManager 和 GameScripts.dll。宿主用成对的 `InstallScriptTasksV1` 与 Shutdown 入口管理工作回调；生成的 EngineApi 表布局和编号沿用原契约。

## 实测结果

| 检查 | 结果 |
| --- | --- |
| 原生 CPU 调度回归 | 12/12。新增 executors 用闸门占住串行执行器，另一个 worker 独立完成，排队工作顺序正确，关闭后投递被拒绝。 |
| Vulkan 定向场景 | 3 个独立进程通过，报告用例时长 281、297、272 ms。 |
| D3D12 定向场景 | 3 个独立进程通过，报告用例时长 202、250、212 ms。 |
| 常规 GPU 回归 | Vulkan 22/22，D3D12 22/22，包括原有脚本宿主与 C# 场景路径。 |
| 最终构建 | `build.bat --config Debug` 返回 0，包含绑定检查、原生模块、托管引擎与游戏程序集，输出 BUILD SUCCESSFUL。 |

两后端首次运行均记录到 General Thread 1、2、3、4。占住一个分块时另一个分块能进入；17 个元素按索引各处理一次，结果顺序与串行对照一致。游戏脚本将两个并行结果汇合，在所选串行执行器上生成绘制数据；宿主在帧间被动等待 ready 事件时任务完成。按实体 ID 和原状态核对玩法更新，然后由场景渲染入口消费本帧可见实例。

两后端的第一帧中心像素均为 RGBA (255, 0, 0, 255)，切换可见实体后变为 (0, 255, 0, 255)，背景为蓝色。脚本计算失败及旧作用域失效后再次尝试应用，两个用例对场景写入均为 0，读回仍是绿色。首次 Vulkan 运行中两个可见 ID 分别为 `b672dc8a-e4bb-4e62-a53b-a26d1c51dfd9` 和 `3bbd14a6-e809-4fe3-8da3-e7406b47e136`，每个进程的 UUID 独立生成。

关闭用例覆盖重复注册、替换、同一对象重新激活，以及从 worker 注销场景。关闭时已排队委托未执行，正在执行的委托经强制 GC 后仍能返回并以取消完成。单任务错误和分块错误保留 FormatException 及原因；其他来源的 OperationCanceledException 可观察为故障。分块错误与取消同时发生时父任务保留故障，并等待已开始的兄弟分块退出。六个定向进程都在宿主关停后记录 `queued=0 running=0 retained=0 groups=0`。

## 复跑

在仓库根目录执行：

```powershell
.\build.bat --config Debug
python Tools/check_task_scheduler.py
python Tools/run_gpu_regression.py
```

定向用例单独启动进程，因为最后一步主动关闭宿主。以下 Python 从仓库根目录运行，每个进程限时 75 秒；脚本内的工作闸门限时 8 秒。

```python
import json
from pathlib import Path
import subprocess

for backend in ("vulkan", "d3d12"):
    for run in range(1, 4):
        report = Path(f"tmp/scoped-tasks-{backend}-{run}.json")
        subprocess.run(["out/build/x64-debug/bin/GPUBackendTester.exe",
                        "--test", "TestScopedScriptTasks", "--backend", backend,
                        "--headless", "10", "--report", str(report)], timeout=75, check=True)
        row, = json.loads(report.read_text(encoding="utf-8-sig"))
        assert row["name"] == "TestScopedScriptTasks" and row["status"] == "pass"
```

定向场景的耗时包括测试闸门、GC、图形读回与显式关停，用途是复跑定位。帧内性能仍需用实际游戏负载单独评估。
