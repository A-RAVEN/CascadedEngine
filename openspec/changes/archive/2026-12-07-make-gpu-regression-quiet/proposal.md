## Why

日常运行双后端回归会反复弹出测试窗口，有些还会抢走键盘焦点。大部分绘制结果可以直接读回 GPU 纹理，开发者应能在继续使用桌面的同时获得可信的回归结果。

## What Changes

- 以现有 Python 回归入口提供默认静默套件，在 Vulkan、D3D12 上运行原生绘制断言和 C# 场景网格验收。测试进程及其子进程均不得显示窗口或取得前台焦点。
- 提供显式桌面集成套件，保留真实交换链、呈现、窗口交互等覆盖。现有用例按名启动和手动观察仍有入口。
- 允许正常的 C# 场景绘制路径接受宿主提供的离屏目标，复用同一份场景翻译、网格加载及提交逻辑。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `unattended-gpu-regression` 规定日常静默回归、桌面集成覆盖以及分套件报告。
- `cli-test-selection` 增加显式套件选择，并区分有限帧数与窗口可见性。
- `csharp-scene` 允许宿主指定离屏目标，保留窗口呈现及两种目标的像素验收。

## Non-goals

C# 可视化示例合集、编辑器 Scene View 接入和专用 CI 机器部署各自后续排期。本次保留 C++ 图形后端回归。

## Impact

涉及 `Tools/run_gpu_regression.py`、`Test/GPUBackendTester`、托管测试启动逻辑、`Scripting/Managed/Scene` 和测试文档。沿用现有 GPUGraph、GPU 读回以及超时和日志预算。
