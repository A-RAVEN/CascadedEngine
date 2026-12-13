# 视口所有权与脚本重载

2026-12-13 Windows x64 Debug。先在根目录构建，再依次执行。编辑器测试使用本机端口，应串行运行。

```powershell
.\build.bat --config Debug --render-fixtures
python -B -X utf8 Tools/check_viewport_lifecycle.py
python -B -X utf8 Tools/CodeGen/check_binding_slots.py
python -B -X utf8 Tools/CodeGen/check_graph_records.py
python -X utf8 Tools/CodeGen/check_bindable_audit.py
python -X utf8 Tools/check_csharp_host_readme.py --product-dir out/build/x64-debug/codegen/bindings
.\out\build\x64-debug\bin\CoreTests.exe
python -X utf8 Tools/check_generated_graph.py
```

## 实测

生命周期脚本 10/10，两个后端均无图形 API 错误。每个自动用例核对 29 条按顺序出现的读数，每个旧版用例核对一次显式提交。原生测试还读回像素，并要求失败动作在工程侧有明确的拒绝标记，防止误把其他异常当作测试通过。

| 场景 | Vulkan | D3D12 | 核对项目 |
| --- | --- | --- | --- |
| 显式离屏 | 通过 | 通过 | 1 次执行、0 次呈现、蓝色 |
| 自动离屏 | 通过 | 通过 | 64×64、96×48、尺寸变化前的引用失效、无窗口呈现 |
| 显式窗口 | 通过 | 通过 | 1 次工程图、1 次宿主呈现 |
| 自动窗口 | 通过 | 通过 | 每帧宿主呈现 1 次，失败时黑色，禁止持久参数捕获借用颜色 |
| 编辑器 | 通过 | 通过 | 真实预览与试玩、脚本重编、停止后切换、候选被拒后回退、撤销登记、资源退出 |

- 重复登记在工厂建立之前拒绝。两个 Pass 仍只执行一次工程图。跳过、录制后异常、空图、仅加载旧颜色以及末次清除但丢弃结果均为 execution=0、pixels=black。
- 跨视口或过期的图、颜色、设备、缓存的 Pass、多附件数组、自有图捕获、旧字段 AddPass 与 Rast、直接 ExecuteGraph、显式 SubmitGraph、旧 Clear、呈现、销毁均有拒绝用例。吞掉呈现或过期图异常再返回 true 仍为零次执行。自有图两次成功执行，主图仍各执行一次。
- 编辑器先显示蓝色，试玩中加载候选后保持蓝色，停止试玩后切换为红色。新版本在录制旧颜色时收到 InvalidOperationException。重复登记的候选被回收，红色继续显示。移除登记后恢复空背景。预览和游戏均记录 Dispose。旧预览退出后的保留借用图数为 0，失败候选退出时当前有效版本仍保留 1 张，最终为 0。该指标只统计宿主拥有的视口图。GPU 同步沿用 WaitIdle，没有测量异步流水线吞吐。
- 日志在 tmp/viewport-lifecycle。失败时用 --backend 和 --case 隔离，先看 action、observed、execution、present、pixels，再查 viewport-rejected 与视口错误。编辑器用例还检查 viewport-reload rejected-old-color 及 viewport-retired liveBorrowed=0 的出现顺序。

## 构建、审计及回归

首次发现新方法时审计表缺行。更新持续维护的绑定表并把查询定义放在类外，避免把内部调用误判为公开方法。`build.bat --config Debug --update-methods` 仅追加 StoresExternalColor 和 HasPresentation，偏移 160 和 168，原槽不变。首次完整生成时声明顺序检查误报 Create 的位置。改用实际 C++ 函数表顺序对照 C# 字段，保留声明集合核对。交换声明顺序、物理槽错位、退役槽、增量分配回归均通过。最终 BUILD SUCCESSFUL，52 个接口，绑定审计 18 个接口 163 条方法零问题，探针文档检查零问题。旧夹具保留弃用警告。

CoreTests 退出 0。当前环境 mimalloc 重定向警告仍在。录制生成器的 51 个命令检查通过。重新运行 C 的双后端原生和托管结构、三图逐字节对照均通过。

网页清屏两段合并后与独立 Clear 程序源文本一致。按教程运行 Vulkan 离屏两帧，renderFrames 从 1 到 2，均为 pass=1、execution=1、present=0、liveBorrowed=1。Edge 无头检查页内锚点、搜索、两种录制的数量演示及 320 至 1440 像素布局均通过。
