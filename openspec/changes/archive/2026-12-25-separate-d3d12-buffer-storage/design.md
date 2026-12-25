## Context

GM-06A。D3DBufferObject 当前独占 GPUResource、末态、GraphAccess 与视图。普通上传用原生 Width 校验，SRV 的 FirstElement 和读回源地址从零开始。GM-06B 需要在分批前取得稳定物理身份。

## Goals / Non-Goals

**目标**　分离 D3D12 逻辑 Buffer 与物理存储。

**范围外**　不启用池化，不修改图内别名分配及上层 C++、C# 接口，不调整队列依赖算法。

## Decisions

1. US1 仅在 D3D12 后端内部引入物理存储所有者。它托管 GPUResource、设备代际、ResourceState 与 GPUResourceAccess，独立于逻辑描述符和视图。逻辑对象持有强引用、基址、逻辑长度、保留长度和不可混用的分配代际。身份不以可复用裸地址或名称为唯一依据。普通分配仍一对一，物理基址为零。图内临时别名沿用原来的分批后分配。
2. US2 用同一后端解析逻辑范围。先校验 count × stride、相对偏移和剩余长度，再安全加基址并验证物理边界。SRV 起始元素必须能整除步长且字段可表示，元素数等于逻辑容量。原始与类型化上传、视图缓存、直接读回都使用同一范围，上传源偏移保持独立。独占路径保留 UAV、常量、顶点、索引等原语义。
3. US1 保持设备归属、Shader 版本、执行槽保活、描述符退休和跨图访问记录。统一走已有提交所有者，避免分配器或调用方改写状态。测试构建用真实解析函数核对非零基址，实际共享存储留给 GM-06C。

## Risks / Trade-offs

仅检查原生 Width 会允许越过逻辑边界。用基址 80、长度 80、相对偏移 12 写 4 字节得到 [92,96)，偏移 79 写 2 字节必须失败。另测乘加溢出、失效代际和视图错用。

## Migration Plan

先切换存储所有权，再切换解析入口。对比 GM-02A 的独立对象与分配计数，未启用共页时可以独立回退。

## 验收矩阵 v2

- 私有探针随 GS-02 的 TestSyncLifetime / TestGraphResourceReuse 运行。对照同描述的两个真实独占对象，要求原生资源、物理身份和切片代际不同且基址为零，写入一方的历史和末态不影响另一方。保留同址重建、双队列读者、过期完成点被拒和新对象干净的检查，并检查新存储身份。内容隔离另由 GM-02A 的部分更新和逐项验证证明。身份由设备代际和非复用分配序号组成，不能只看视图或逻辑地址。
- 生产换算函数的值例使用物理宽 256、基址 80、保留 96、逻辑 80。字节写 12/4 得 [92,96)，76/4 成功，79/2 和零长度失败，完整读回 [80,160)。独立 staging 源偏移不能再加目标基址。SRV 的 FirstElement/NumElements/Stride 为 1/1/80，另测零步长、非整基址、乘积回绕非零、相对加法和物理加法溢出、容量不足、count/stride 的 UINT 截断拒绝及 UINT64 起始元素不误截断。用例必须经过真实转换与字段填充。核查创建前校验、typed/raw 汇合、缓存、Map 和 GPU Copy、VB/IB 和整资源屏障接线。探针失败使测试失败且保留分组记录。
- 本机 RelWithDebInfo，探针 ON。Tools/check_gpu_queue_dependencies.py 验 GS-02，check_gpu_sync.py 验四阶段队列顺序、退休及图内切换，check_d3d12_buffer_views.py 验 cycles/failure/rebuild，不传 baseline。check_gpu_memory.py collect 及 summary 在 D3D12 上跑 persistent 和 regression。核对 separate/packed 各 80000 B、1000/1 分配、部分更新、提前释放和最终排空，避免按驱动物理字节判错。四项图回归以具体用例报告、内容、时序及退出为准，保留 Ordinary 的越界拒绝、零提交和旧内容检查。归档每项原始结果和离线复算，恢复 OFF 普通构建并以 --normal 复跑 GS-01。
- 不声称已覆盖真实非零共页 GPU、Debug 专用分支或 CPU 可见堆真机路径。保持公开接口、图内别名算法及所有者边界。
