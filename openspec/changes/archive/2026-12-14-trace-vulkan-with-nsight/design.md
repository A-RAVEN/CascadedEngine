## Context

G3 的配对统计无法解释 CPU 等待时 GPU 在做什么。手动检查采集工具的退出码也无法发现空报告、缺少标记和采集权限问题。

## Goals / Non-Goals

用可关闭的 NVTX 阶段、Vulkan 调试标签和 Nsight 命令行追踪同一窗口负载，提取机器可读时间线和硬件计数。不修改 C# 接口，不自动提权，不将采集结果当作无探针耗时。

## Decisions

保留 GraphSubmissionProbe 的 CPU 事件语义，独立挂接可选注释。按需给 Vulkan 命令缓冲添加 Pass 标签。使用 Systems 记录 API 与 GPU 时间线、Graphics 单独采样硬件计数。保存运行命令、工具版本、配对输出与缺失数据错误。

## Risks / Trade-offs

驱动、温度和窗口系统影响尾延迟。隔离计时、采集和正确性验证，数据不足时明确标注。失败时关闭实验选项即可恢复默认路径。
