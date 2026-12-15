# 图提交性能实验

## 交错对照（G3）

Windows x64，在仓库根目录执行。每次选择新的输出目录，运行时保持相同电源、窗口可见性和驱动设置，停止其他构建与图形负载。不要同时运行性能采集器或验证层。引擎日志与托管脚本仍属于工作负载。

~~~powershell
.\build.bat --config RelWithDebInfo --render-fixtures
python Tools/check_submission_pairs.py
python Tools/benchmark_vulkan_pairs.py --project Mesh3D --surface window --output tmp/mesh-window
python Tools/benchmark_vulkan_pairs.py --project Mesh3D --surface offscreen --output tmp/mesh-offscreen
~~~

支持 Clear、TwoPass2D 和 Mesh3D。每个进程使用同一个 GPUBackendTester 和 Vulkan DLL，测试专用的 CASCADED_SUBMISSION_PATH=batch 仅在 TestViewportGraphs 的提交探针场景强制逐批提交。merged 走默认路径。两者都保留交换链等待、混合队列逻辑和帧尾等待。默认 10 对进程，--pairs 须为至少 10 的偶数。AB、BA 交替，避免顺序固定。首帧后预热 300 帧，接下来 1000 帧仅测 Host.Tick 的 CPU 墙钟时间。另做像素回读、提交与等待次数审计、窗口尺寸变化检查。计时帧不打开后端阶段探针。退出码 0 表示检查通过，参数、程序或数据错误返回非零。

普通入口允许提交后返回。每张图分别记录同步路径的 batchWait 或成功接管资源后的 deferredSubmit。deferredDispatch 统计有延迟回收证明的图实际发出的提交次数，一张逐批执行的图可能贡献多次。复算 H6 前的历史文件时该字段默认取零。contextWait 表示上下文池压力，drainWait 表示切换至同步操作前排空已提交工作。两者都与宿主显式等待分开统计。

- ticks.csv.gz 按试次和路径保留每个稳定帧的纳秒值。pairs.csv 按启动顺序记录进程级分位数、起止时间和审计计数。原始日志在 logs 目录。
- summary.json 中 batch_ms 和 merged_ms 是各进程最近秩分位数的中位数。delta_pct 先在每对内算 (merged / batch − 1) × 100，再取中位数。负数代表耗时减少。ci95_pct 按进程对做 10000 次有放回重采样，报告 2.5% 与 97.5% 分位数。十对只能提供初步估计，跨零不能判定方向。此处的 Tick 不是显示时间或纯 GPU 时间。
- gpu.csv 由可用的 nvidia-smi 每秒记录驱动、频率、温度、功率和负载。安装 psutil 后 cpu.csv 保留系统 CPU 利用率、系统报告的 CPU MHz 和交流供电状态。系统报告频率可能为标称值，不能据此认定频率恒定。采样按墙钟与进程区间对应，不做逐帧归因。缺少采样工具时检查 summary.json 的采样标志。

离线复核使用 `python Tools/benchmark_vulkan_pairs.py --replay --output tmp/mesh-window`。读入原始帧、进程数据和摘要，逐条核对顺序、计数及重算结果。本机窗口实测输出为 `PASS Mesh3D window 20000 ticks`。

## Nsight 命令行采集（G4）

先在 Windows x64 上安装 Nsight Systems、Graphics，并让 CMake 找到 NVTX 3 头文件（CUDA_PATH 下的 include 或 CA_NVTX_INCLUDE_DIR）。没有头文件也能构建和使用 G3，显式请求注释时测试会给出错误。安装头文件后可执行 `.\build.bat --config RelWithDebInfo --configure --render-fixtures`。脚本仅使用已有权限。首次 Systems 使用可能需要在提权终端注册 Vulkan 层，Graphics 需要 GPU 性能计数器访问权限。

~~~powershell
python Tools/check_trace_vulkan.py
python Tools/trace_vulkan.py --kind systems --path batch --output tmp/sys-batch
python Tools/trace_vulkan.py --kind systems --path merged --output tmp/sys-merged
python Tools/trace_vulkan.py --kind graphics --path merged --output tmp/gpu-merged
python Tools/trace_vulkan.py --analyze-only --output tmp/sys-merged
~~~

默认选择 Program Files 下版本号最高的 x64 CLI，可传 --tool 指向特定 exe。默认 Mesh3D 真实窗口，--surface offscreen 切换离屏。每次采集使用独立目录。capture.json 保存工具版本、命令和哈希，capture.log 记录诊断。输出 PASS 表示产物通过校验，失败返回非零。采集和无探针计时分开进行。

Systems 使用 NVTX、Vulkan API 和命令缓冲时间线，关闭 CPU 采样和上下文切换。稳定帧和提交阶段通过线程内嵌套范围对齐。timeline.csv.gz 每行代表一个稳定 Tick，时间为纳秒。main、presentGraph 与内部阶段、API 互相嵌套，不能相加。submits、waits、buffers 为次数。gpuCommands 为命令缓冲区间长度之和，gpuSpan 为每次提交的首尾跨度之和，均不能直接解释成硬件忙碌时间。submitToStart 从提交入口到首个缓冲开始，包含驱动开销。标签区间与缓冲区间分开。可用 --analyze-only 重读 SQLite、测试 JSON 和日志。

Graphics 单独运行，预热后按提交数触发，导出整段硬件指标。工具导出后会主动结束应用，测试程序可能来不及写报告。只用该次运行证明采集，功能通过另由完整运行验证。不要把硬件采样区间当成与 Systems 完全相同的帧。

本机 Systems 2026.6.1 采集示例输出为 `PASS systems merged E:\Projects\CascadedEngine\tmp\g4-merged\summary.json`。Mesh3D 窗口的 gpu_labels 包括 main/render[0]、presentGraph/render[0] 与 transfer。Graphics 2026.4.1 的 metrics 按指标保留每列采样值，非数值单元记为 null。示例 `PASS graphics batch E:\Projects\CascadedEngine\tmp\g4-hw-batch\summary.json`。

## 同进程定位（G5）

~~~powershell
python Tools/diagnose_vulkan_submission.py --output tmp/g5-pairs
python Tools/diagnose_vulkan_submission.py --replay --output tmp/g5-pairs
~~~

使用与 G3 相同的构建，固定 Mesh3D，默认窗口、离屏各启动 10 个独立进程（--processes 可传更大的偶数）。输出次序按进程对轮换。每进程预热 300 帧，按 ABBA 或 BAAB 顺序运行 20 轮，A 为逐批，B 为合并。每块先验证单帧的提交和等待次数，随后连续计时 25 个无阶段探针的 Tick。相邻同路径块也保留相同的审计帧。每条路径各 1000 个计时样本，结束后按起始路径另做像素和尺寸检查，跨进程比较输出。开关 CASCADED_SUBMISSION_INTERLEAVE 仅用于测试程序。

blocks.csv.gz 每行一个区块，含路径、进程、审计结果和 25 个 Tick 纳秒值。summary.json 记录每进程的分位数及跨进程配对区间，算法与 G3 相同。退出码 0 表示采样与校验成功，性能方向由报告判断。--replay 离线检查每块、重算区间并核对摘要。无 GPU 时可只运行单元测试和回放。

预设主指标是窗口 P50 的配对差。95% 区间完全为正且单批离屏没有同向显著变化时，优先检查合并路径。区间跨零表示方向未定。P95、P99 另行报告。G4 仅用于定位 API 和 GPU 开销。驱动、工作负载或窗口状态变化后重新采集，不能用这组实验反推旧驱动上的绝对帧率。

本机首轮示例 `window 50 -7.62 [-8.34, -6.14]` 对应窗口 P50 配对耗时中位数下降 7.62%，括号内为百分比区间。独立复跑为 `window 50 -8.26 [-10.52, -2.55]`。
