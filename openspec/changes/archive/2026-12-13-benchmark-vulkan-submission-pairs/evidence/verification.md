# Mesh3D 提交配对实验

2026-12-13。Ryzen 9 7945HX、RTX 4070 Laptop、Windows 11、驱动 621.47。使用 build.bat --config RelWithDebInfo --render-fixtures，测试与计时都使用同一二进制。构建成功，三个单元测试与旧探针自测通过。旧驱动和新驱动的测量不混用。

~~~powershell
python Tools/check_submission_pairs.py
python Tools/profile_graph_submission.py --self-test
python Tools/benchmark_vulkan_pairs.py --output tmp/g3-window --surface window
python Tools/benchmark_vulkan_pairs.py --output tmp/g3-offscreen --surface offscreen
~~~

每个目录可用 python Tools/benchmark_vulkan_pairs.py --replay --output 加目录名离线验证。每次单独起进程，预热 300 帧，记录 1000 帧，10 对交错。中位数、P95、P99 均按进程计算，配对百分比及 95% bootstrap 区间见各 summary.json。稳定帧只计 Tick 时长，额外 33 个审计帧检查提交、等待和呈现。GPU 时间戳、验证层和 Nsight 不参与计时。保留机器采样，CPU MHz 是操作系统报告值。没有直接测量 CPU 封装功耗与温度。

窗口 20000 帧。审计中逐批 4 次提交及 4 次等待，合并 2 次提交及 2 次等待。每帧呈现一次，图外 idle 计数为 2。两组 P50 的中位数分别为 3.892 和 3.717 ms。十对中仅四对合并更快，逐对百分比的中位数 +8.89%（95% 区间 −33.29% 到 +22.74%）。两个边际中位数之比不等于配对百分比中位数。P95 与 P99 区间也跨零。CPU 占用 19.6% 到 96.7%（排除 psutil 首个零样本），GPU 图形频率采样为 1605 MHz、温度约 60°C。无法从该组数据确认 G2 存在稳定回退。

离屏 20000 帧，两组都只有一个批次、一次提交、一次等待，没有呈现。P50 配对差 −16.62%（95% 区间 −33.17% 到 +59.96%），同一路径也有明显的跨进程波动。两种输出分别完成全量回放，哈希一致，P50/P95/P99 及区间重算全部匹配。G5 将以同进程交替块缩短配对间隔。
