# G2 窗口回退调查

## 范围

Windows 11、Ryzen 9 7945HX、RTX 4070 Laptop、621.47。当前二进制内比较逐批 A 与合并 B，共用取得信号等待修复。目标是检查合并策略本身。早期 G2 数据来自不同驱动环境和不同时段，无法用本实验确定当时的单一原因。G3 的跨进程窗口 P50 配对差 95% 区间为 −33.29% 到 +22.74%，单批离屏也有大幅漂移。

~~~powershell
.\build.bat --config RelWithDebInfo --render-fixtures
python Tools/check_submission_pairs.py
python Tools/profile_graph_submission.py --self-test
python Tools/diagnose_vulkan_submission.py --output tmp/g5-pairs
python Tools/diagnose_vulkan_submission.py --output tmp/g5-repeat
~~~

每轮按进程交替 ABBA 与 BAAB，窗口和离屏各 10 进程。预热 300 帧，每块 1 个独立审计帧加 25 个纯 Tick 计时帧，80 块。每进程每路径 1000 帧。跨进程用起始路径另做像素和尺寸检查。每轮原始块、每进程各分位数、环境与摘要随附，在根目录执行 python Tools/diagnose_vulkan_submission.py --replay --output 加归档内对应子目录即可复核。分位数定义及重采样方法与 G3 相同，统计单元是进程。CPU 读数涵盖其他系统负载，GPU 采样含进程启动和退出。

## G4 定位

使用 G4 的两份 Systems 原始采集，在本目录运行以下命令。参数为 SQLite 地址与输出路径。CSV 行号按稳定帧从 0 对应 G4 归档时间线，可用两份压缩 CSV 直接复算。未将本机完整 GPU 报告纳入 Git。

~~~powershell
python inspect_present.py E:\Projects\CascadedEngine\tmp\g4-batch\engine.sqlite present-batch.csv.gz
python inspect_present.py E:\Projects\CascadedEngine\tmp\g4-merged\engine.sqlite present-merged.csv.gz
~~~

每个 Tick 的主图是 1 次提交。呈现图有 3 个命令缓冲，按 CPU NVTX 范围和 Vulkan 提交关联 ID 匹配对应 GPU 区间。两份各 1000 个稳定帧。下表为呈现图内每帧合计的中位数（µs）。同一项取独立中位数，不相加。间隔是相邻缓冲之间的非负时间差之和，不能推出整块 GPU 都在空闲。

| 指标 | 逐批 | 合并 |
|---|---:|---:|
| 提交与围栏等待次数（各） | 3 | 1 |
| vkQueueSubmit | 117.39 | 47.19 |
| vkWaitForFences | 246.69 | 110.62 |
| GPU 命令缓冲间隔之和 | 245.25 | 4.83 |
| GPU 第一个缓冲起点到最后一个终点 | 284.50 | 46.63 |
| vkQueuePresentKHR | 226.19 | 267.54 |
| 呈现图 CPU 范围 | 996.44 | 821.30 |

两条路径实际执行相同数量的命令缓冲，合并主要减少呈现图批次之间的主机往返。此次 Present 调用自身更慢。G4 观测的全帧 vkDeviceWaitIdle 合计中位数分别约 391 和 396 µs。采集器影响时间，采集结果只用于定位。没有证据支持移除帧尾等待或削弱同步屏障。

## 同进程计时

以下为 B 相对 A 的逐进程配对百分比中位数，括号内为 95% bootstrap 区间，负数表示更快。主指标为窗口 P50。其他分位数属辅助分析，未做多重比较校正。

| 输出 | 轮次 | P50 | P95 | P99 |
|---|---|---:|---:|---:|
| 窗口 | 首轮 | −7.62% (−8.34, −6.14) | −7.24% (−10.25, −3.45) | −6.81% (−12.13, −2.41) |
| 窗口 | 复跑 | −8.26% (−10.52, −2.55) | −4.04% (−8.57, −3.43) | −4.07% (−9.69, +1.18) |
| 离屏 | 首轮 | +0.19% (−0.40, +1.20) | +3.37% (+1.11, +8.70) | −0.67% (−4.42, +7.70) |
| 离屏 | 复跑 | +0.85% (−0.57, +1.71) | +0.26% (−4.73, +2.35) | −1.08% (−8.15, +1.62) |

两轮 40 个进程、3200 次块审计、80000 个计时 Tick 离线复核通过。所有窗口进程的合并 P50 都更短，18/20 的 P95 更短，复跑 P99 区间跨零。单批离屏没有切换实际提交路径，其首轮 P95 增加未能复现。系统 CPU 采样最高 98.6%，GPU 图形频率采样 210 到 1605 MHz，不能假定机器负载稳定。G2 的整帧回退在当前驱动与此工作负载下未复现，保留默认合并、跨队列回退与帧尾同步。结论仅适用于该窗口路径，不能外推到其他机器或旧驱动。

构建成功，四项配对单测、三项追踪单测和原探针自测通过。用首轮副本分别删除、重复区块、调换路径、篡改像素，全部被拒绝。另运行 python Tools/profile_graph_submission.py --backend vulkan --runs 1 --project Mesh3D --surface window --verify-merged --output tmp/g5-default，关闭交错时普通探针开关两次均通过，像素哈希 5200292676298989267。
