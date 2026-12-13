# G2 验证记录

2026-12-13，Windows，Ryzen 9 7945HX，RTX 4070 Laptop GPU。原生 RelWithDebInfo，托管 Release。基线 b99c4d3 和本次变更均使用同一构建命令。

~~~powershell
.\build.bat --config RelWithDebInfo --render-fixtures
# 在基线运行
python Tools/profile_graph_submission.py --backend vulkan --output tmp/g2-before
# 改动后重新构建并运行
python Tools/profile_graph_submission.py --backend vulkan --verify-merged --output tmp/g2-after
python Tools/profile_graph_submission.py --backend vulkan --verify-merged --project Mesh3D --output tmp/g2-repeat
python Tools/check_gpu_timing.py
python Tools/check_frame_submission.py --output tmp/g2-regression
$env:VK_INSTANCE_LAYERS='VK_LAYER_KHRONOS_validation'
$env:VK_LAYER_SETTINGS_PATH=(Resolve-Path tmp/g2-regression).Path
python Tools/check_viewport_lifecycle.py --backend vulkan --build out/build/x64-relWithDebugInfo --results tmp/g2-views
~~~

## 结论

基线和候选分别采集，未交错。每工程、每输出、每探针模式各三进程，每次预热五帧后取 31 个稳定帧。comparison.md 报告关闭探针时的 Tick 和开启探针时的阶段耗时。各目录保留环境、逐帧与调用记录、配对统计、检查结果和分位数。计时不启用验证层。36 对像素哈希、尺寸变化、主图、呈现、计时查询和外层等待次数均一致。逐帧检查每个图一次提交和一次批次等待。

- 窗口按 Clear、TwoPass2D、Mesh3D 顺序，每帧提交和批次等待各由 4、6、4 次降至 2 次，主图与呈现图各一次。离屏由 1、3、1 次变成各 1 次。帧尾 WaitIdle 保留。
- TwoPass2D 窗口批次等待中位数从 1.173 降至 0.449 ms。Clear 窗口和 TwoPass2D 离屏的 Tick 中位数上升。Mesh3D 窗口基线、首次、复测的中位数分别为 2.960、4.341、3.289 ms，P95 为 4.894、5.975、5.143 ms。复测仍慢约 11%。离屏本来就只有一次提交，中位数分别为 2.071、2.970、1.884 ms。复测所有检查与首次相同。进程间波动明显，尚未分离屏障成本和环境影响，不能推断整体帧率提升。后续宜交错采样并测量呈现等待。

## 正确性

构建和 GPU 计时检查通过。双后端各五例通过，另有 Vulkan 显式与自动视口各两种输出及编辑器共五例通过。validation.txt 摘录验证层及探针标记，regressions.json 保存结果。十个 Vulkan 用例均确认开启同步验证，最终无 VUID、SYNC-HAZARD 或 Validation Error。两个后端各核对 105 笔上传。双通道测试的五张临时图像链连续八轮校验 64×64 红黑像素，每轮一次提交、一次等待、11 个别名屏障事件。

首次同步检查在混合队列计时测试中发现交换链首次布局转换早于取得信号等待，报告 SYNC-HAZARD-WRITE-AFTER-READ。将有效取得信号的等待范围扩大到 ALL_COMMANDS。常量颜色测试触发 VUID-VkShaderModuleCreateInfo-pCode-08740，按设备查询结果启用 DrawParameters。修复后全量重跑通过。

未注入设备丢失或真实超时。若出现像素差异、同步冲突或提前复用，回退本次提交以恢复 b99c4d3 的逐批等待。
