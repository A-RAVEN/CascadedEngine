# GM-10B 执行记录

基线 84667641，12 月 26 日 18:19 开始前审，目标 21:00 北京时间。前置 GM-10A、GM-02D、GM-07B 已归档。out/gm10/b/limits.txt 与 summary.txt 记录 RTX 4070 Laptop 0x2860，maxStorageBufferRange=4294967295，maxBufferSize=1 TiB，bufferImageGranularity=1024。驱动 621.47，初始可用 6066 MiB。全程本机离屏，无登录。

## 设计阶段面向测试用例编程专项审查

b_pre 指出原有组号即块号、全图回退、失败统计与错误传播、堆分类、固定容量查询及同批歧义。核实于两端分配器、VulkanGraphExecutor 和 GPUResourceStates，均纳入 B1。b_input 要求隔离换名、保留清屏区、确认描述范围和故障触点，b_judge 要求真实并存与连续界限、区分专用分配和扩块、对照实际 GS-03。保留原判据及旧场景，额外固定 B1。

- Hardcoding。默认值仅为增长起点，按需求与兼容性决策，张数与图名均是输入。
- Test Overfitting。更换尺寸、对象类型、名称和次序，核实同组多块与超大单体。三组类型掩码必须取全体交集。
- Teaching to the Test。真实提交与内容、峰值、失败时点必查。值例不能代替两端原生路径。
- Benchmark Gaming。不拆散并存输入，证实共同活跃与错峰自然复用，记录额外开销和回退。
- Specification Gaming。专用项局部处理，不靠增大固定上限或全部独占通过。
- Reward Hacking。记录首败、真实尝试、生效结果、重试，变造证据必须检出。仍由原有执行器、队列及屏障收集器负责同步。

三名独立审查者均已复审修订，允许实施。Vulkan 旧判据中的失败前缀应继续由尝试事件核实，失败周期的有效统计必须为零，历史模式保留旧口径。

## 验收前实现专项 B1

编译 fixture1 发现 Vulkan 调用点仍使用旧签名，完成按批次传入后 dx1、probe2 构建成功。B2 原因经 b_pre 与主审查 VMA 13818–13845 和自定义函数表核实，限定两处原生结果转发，维持原契约，单独复审。以下 B1 首测用于查错，B2 完成后另按最终版重测。

- Hardcoding。读 D3D12 MemoryManager、GPUResourceStates，VulkanResourceAliasing、VulkanGraphLocalResourceManager、VulkanPoolRules。容量取需求与默认值的较大者，Heap Tier 与类型交集来自设备，特殊数量只见于夹具、值例与探针隔离。多块由真实空间不足触发。
- Test Overfitting。D3D12 句柄绑定代次、真实块索引与堆类别，Vulkan 按组查各块和独立项，换尺寸、角色、名称无需另路。MSAA 按原生堆能力单独处理。
- Teaching to the Test。GraphBlocksTest、两个 Slang 计算入口、GraphAllocationTest 和实际调用点使用原 GPUGraph。探针仅在实际分配/绑定/绘制处打点或注入。派生的类型、对齐值例不当成跨硬件实测。
- Benchmark Gaming。每张图先左后右两轮，样本读回独立计入。检查器核对实际共同活跃点、唯一物理区间、真实申请与有效统计，保留自然复用回归。诊断扫描按探针隔离。
- Specification Gaming。多块与单体独立，UAV 大 Buffer 两次调度，逐字复算六点。专用隔离单独查同组剩余实际绑定。后端只给原别名规划提供事实，不自行插入提交。
- Reward Hacking。原 check_vulkan_placement 的失败尝试仍按原始事件核对分配、绑定、释放和时序，失败周期改为必须全部清零，旧版读数仅限显式历史复算。check_graph_blocks 含错代、错块、基址、重叠及账目变造。未发现按样本特化，真实命中和回滚待验。

## B2 实施前复核与验收前专项增量

b_pre 核实 VMA 13818–13845、13035–13055 的汇总与允许的私有分发表入口，复审通过。明确使用现有 Windows 后端的 Vulkan loader，限定 AllocateMemory 和 MapMemory 两个转发，调用阶段按线程与 VkDevice 隔离。检查真实入口、静态校验及回退。Hardcoding 不选 GPU 名称或候选序号，使用当前已加载的 loader。Test Overfitting 统一图内原始分配、图像和 Buffer 入口。Teaching to the Test 静态分类与真正的 VMA 调用分开。Benchmark Gaming 原分配和映射仍执行，代价是一次转发和线程局部判断。Specification Gaming 非设备丢失只校正被汇总的 OOM，不吞明确错误，丢失后即使成功也撤销。Reward Hacking 未注入真实设备丢失，保留该限制。不跨实例改表，使用 VMA 公开扩展点。无开放专项疑点。

d1、d2 先行诊断 13 组，均通过，含大图、异尺寸、大 Buffer、两类故障、专用隔离。以 B2 完整矩阵为最终结果。

B2 静审追加核实专用性按 VMA 公开 vmaGetAllocationInfo2 取证，不把单独子区间计作 dedicated。全独立回退刷新 epoch，未入表的迟建 Buffer 也在异常时释放。故障控制保持在隔离构建原生边界，旧时序与负例仍必查。更新检查器拒绝把意外独立分配当作扩块，按六类标准复查未发现样本进入策略或降低判据。

首轮编译告警 C4297 显示两个 D3D12 测试导出在 /EHc 下不可向 C 调用端抛异常。改为 noexcept 与 bool 返回，两端与夹具同步，任何错误必须由测试进程拒绝。复审回调签名、错误路径和检查器，探针失败不得放行，普通生产路径及实验负载不变。

末次边界复审发现 Vulkan 多个小请求可在低于默认块的单次申请上限下合并超限。收紧 BlockCapacity，加入小于默认起点与末端对齐超过物理限制两项值检查。依据来自实际设备属性，排除按演示尺寸设门槛的六项风险，正式输入与通过标准不变。

## 真实回归

最终探针构建 probe6.log，RelWithDebInfo + Tracy。python -B -O Tools/check_graph_allocations.py --probes --results out/gm10/b/a-final 重跑 A2 29 组通过。python -B -O Tools/check_graph_blocks.py --probes --results out/gm10/b/probe-matrix 共 37 进程通过，见 summary.json 与各进程 test_output/TestGraphBlocks.log、stdout.log、report.json 与 config.json。每种后端九张 2K 与单张 6K 物理申请均为 576 MiB。九张分别为 D3D12 两块、Vulkan 三块，6K 一块。三张 3073×3071 两端均为 453574656 字节，分别用一、三块。场景只报告图内绑定底层申请，不含外部目标或驱动驻留。混合图 Buffer 六个位置的 24 字读回匹配，覆盖两处跨界及首尾，未验证其它内容。第二次物理申请与部分绑定故障各在一个独立进程内清理后同实例重试，两端零残留、无信号，失败周期清零。Vulkan 模式 3 受控专用 64 MiB，另八张两块 512 MiB。仅在此硬件映射实测，Tier 1、其它类型交集与真实设备丢失仅值例。python -B Tools/check_vulkan_placement.py --version 2 --results out/gm10/b/placements 包括六条首图路线和同实例恢复，逐次核对实际前缀，均通过。

python -B Tools/check_gpu_alias_handoffs.py --results out/gm10/b/gs 全部 24 个布局图、两组边界、GM-07B 共 16+4 通过，包含真实跨队列、失败前缀及漏交接变造拒绝。python -B Tools/check_vulkan_planning.py --version 2 --compare-gs out/gm10/b/gs --results out/gm10/b/planning 使用同轮证据复核原规划与收集器对照通过。

离线复算 python -B -O Tools/check_graph_blocks.py --probes --offline --results out/gm10/b/probe-matrix 通过 37 项。未观察到 Vulkan 跨图复用已退休的物理块，不据此声称命中。实际验证的是图内自然复用和跨块放置，专用项由隔离探针强制走生产资源感知路径。真实硬件未切换 Tier，未多设备并发注入故障。

普通配置 config-normal1-OFF，./build.bat --offline-fetch --with-tracy --no-configure --render-fixtures 在 normal1.log 结尾 BUILD SUCCESSFUL。python -B -O Tools/check_graph_blocks.py --results out/gm10/b/ordinary 共 32 组、python -B -O Tools/check_graph_allocations.py --results out/gm10/b/a-ordinary 共 21 组通过。归档 evidence 保留构建清单、汇总、代表性故障与跨界日志，manifest.json 记录各来源相对 out/gm10/b 的路径、原始字节数、原始与行尾规范化后 SHA256。

独立交付复审 b_delivery 核对生产与回退、两次专项、普通程序哈希、探针与普通原始报告、部分提交保留、20 份证据与两端时序。未发现开放阻断问题，支持归档。
