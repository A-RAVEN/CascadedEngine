# gpugraph-preparation-workloads Specification

## Purpose
GPUGraph 的 CPU 准备、确定性归并和双后端验证。在隔离样例中比较串行与并行准备，按稳定顺序交给原有构图接口。核对图记录与双后端输出，分开报告 CPU 成本和 GPU 完成等待。

## Requirements
### Requirement: 并行准备产生确定的图记录

GPUGraph 实验 MUST 隔离 CPU 准备数据，在单个合法构图位置按确定顺序归并，保持既有资源依赖。

#### Scenario: 乱序与尾块

- **WHEN** 交换准备块完成顺序，覆盖空批、相同排序键、透明绘制和绑定覆盖
- **THEN** 规范化后的 pass、批次、绘制顺序、资源绑定和参数与串行一致，未并发写同一个图

#### Scenario: 准备中断

- **WHEN** 准备块失败或本批取消
- **THEN** 未完成的计划不提交，所有引用在安全边界释放，下一次可正常执行

### Requirement: 后端输出和 CPU 收益分别验证

实验 MUST 在 Vulkan 与 D3D12 上分别验证输出，并将 CPU 准备耗时与 GPU 等待拆开。

#### Scenario: 逐后端读回

- **WHEN** 在两个后端分别运行串行基线和各候选路径
- **THEN** 每个后端的输出满足预先定义的读回判据，缺失或不匹配不能标为通过

#### Scenario: 归并和等待成本

- **WHEN** 比较不同绘制规模与后台预算
- **THEN** 独立记录准备、汇合、构图、提交、GPU 等待和总耗时，按配对证据标记收益、回退或不确定
