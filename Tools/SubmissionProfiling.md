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

- ticks.csv.gz 按试次和路径保留每个稳定帧的纳秒值。pairs.csv 按启动顺序记录进程级分位数、起止时间和审计计数。原始日志在 logs 目录。
- summary.json 中 batch_ms 和 merged_ms 是各进程最近秩分位数的中位数。delta_pct 先在每对内算 (merged / batch − 1) × 100，再取中位数。负数代表耗时减少。ci95_pct 按进程对做 10000 次有放回重采样，报告 2.5% 与 97.5% 分位数。十对只能提供初步估计，跨零不能判定方向。此处的 Tick 不是显示时间或纯 GPU 时间。
- gpu.csv 由可用的 nvidia-smi 每秒记录驱动、频率、温度、功率和负载。安装 psutil 后 cpu.csv 保留系统 CPU 利用率、系统报告的 CPU MHz 和交流供电状态。系统报告频率可能为标称值，不能据此认定频率恒定。采样按墙钟与进程区间对应，不做逐帧归因。缺少采样工具时检查 summary.json 的采样标志。

离线复核使用 `python Tools/benchmark_vulkan_pairs.py --replay --output tmp/mesh-window`。读入原始帧、进程数据和摘要，逐条核对顺序、计数及重算结果。本机窗口实测输出为 `PASS Mesh3D window 20000 ticks`。
