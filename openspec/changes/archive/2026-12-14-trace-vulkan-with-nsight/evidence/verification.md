# 两种 CLI 联合验证

2026-12-14，Windows 11，RTX 4070 Laptop，驱动 621.47。RelWithDebInfo + 托管 Release，NVTX 头文件来自 CUDA 12.8。以 Tools/SubmissionProfiling.md 的构建和采集命令运行，另执行 python Tools/trace_vulkan.py --kind graphics --path batch --output tmp/g4-hw-batch。

- build.bat --config RelWithDebInfo --render-fixtures 成功。NVTX 头文件在 Winsock2 之后引入，避免 Windows 类型重定义。python Tools/check_trace_vulkan.py 三项通过。关闭标记后 python Tools/check_frame_submission.py --output tmp/g4-check 两后端共十例通过。
- Systems 2026.6.1。g4-batch 与 g4-merged 各 1000 帧 Mesh3D 窗口实测，二进制哈希、像素相同。逐帧 4 个缓冲，提交与等待各 4 → 2。每份完整采集含主图 1370、呈现图 1369、传输 1371 条 GPU 标签（包含热身和验证帧）。csv.gz 只保留 1000 个稳定帧，计时单位 ns。时间线含工具开销，不外推帧率。
- Graphics 的 g4-graphics 为合并路径，g4-hw-batch 为逐批。两份各 122 项指标，分别 12、13 列，均有实际 SM 活动。ngfx 导出后主动终止应用，因此末尾连接关闭，单独用完整 Systems 测试与未采集回归验证正确性。四份采集均通过 --analyze-only 重读。归档保留提取后的时间线与指标，原始私有格式文件留在本机 tmp 对应目录。
