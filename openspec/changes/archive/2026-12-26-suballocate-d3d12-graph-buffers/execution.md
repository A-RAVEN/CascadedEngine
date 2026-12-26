# GM-10D 执行记录

基线 b8de3c66，预定北京时间 12 月 27 日 01:00 截止。GM-10C 仍见 64 个 80 B 输入独占 4 MiB。对照 RA-02、GM-06B 的按实际使用与物理身份同步、原工件和两份主规范，临时页独立于持久池。

## 面向测试用例编程专项审查 · 设计

- Hardcoding　准入按实际用途、批次、对齐及页容量。80、124、256、1028 B 与指定次数是回归输入。更换为非四倍上传、不同步长和异名也要匹配。
- Test Overfitting　同批可容纳两份的对象要实际共页。混入独立写对象、不同队列和较晚初始化，不得取消其他组。大对象独立由页容量和对齐成本决定。
- Teaching to the Test　真实复制与着色读取独立取证。检查无消费者的生产上传保留，避免靠新增消费者改变用途。逐对象对照逻辑身份、内容、视图和命令。
- Benchmark Gaming　同数独占与等量单体分开，核对额外等待前缀与屏障，不把减少业务工作量或隐去临时成本算作优化。
- Specification Gaming　覆盖单命令和全页两个层次。相同堆不同原生对象不算页内共用，两个只读范围重叠也不合法。沿用原收集器、批次、Fence 与生命周期。
- Reward Hacking　逻辑越界、损坏映射、隐藏成员和错误回退原因均应被拒绝。旧 GS 与 GM-10C 的历史条件单独识别，不用旧证据判定当前通过。

前审 d_pre、gm10d_inputs、gm10d_criteria 指出跨 TransferPass 丢失顺序、逐切片重复屏障、无效 IBV 被跳过、物理宽度误用、非活跃描述符、只读重叠、纯上传无法直接读回和旧统计依赖。已修订 D1，待复核。

D1 三方复核通过。保留同页 A→B→A 的重复写顺序和跨 TransferPass 位置。测试入口为 GM-10C 已验证的本机 D3D12 离屏 GPUBackendTester，纯上传旧对照最大 1000 个 64 KiB 放置，远低于前置 576 MiB 验证。受控损坏仅探针，原始轨迹分段收集。专项无未决阻断项，可实施。

## 面向测试用例编程专项审查 · 实现与回归验收前

- Hardcoding　GraphBufferPages.inc 的 64 KiB 来自普通放置粒度，授权对照只看探针模式。所有逻辑描述先校验，传输用字节对齐，结构化视图按实际 stride，VB/IB 按 DWORD 合成最小公倍数。未见样本名、尺寸和数量限定。常量测试的历史页数是明确版本化的旧档预期。
- Test Overfitting　同一生产调用处理 137 B 字节、含 12/16 B 步长的结构化读取及 IA，覆盖不同读批。异步按完整读批队列轨迹及首次批次复核，Direct 组不按读者末批切分。Shader 写、跨阶段再写及超页独立，不取消其他组。
- Teaching to the Test　Collect、CheckOwners、CheckBufferPages、CheckPlacements 先后核对生效命令、每页真实资源与逻辑区间。真实 CPU 描述符、GPU 表、VBV、IBV、上传两端、完整输出核查。错误写绑定在规划后注入到待复核命令位置，只读重叠直接改真实放置切片，均仅探针一次。终止整个图后同实例重试。
- Benchmark Gaming　等量单体、同数独占、纯传输和真实读取组分列。检查实际放置和提交，跨队列等待前缀不变。重复写经 AddBufferUse 和 ExecuteBefore，不对无交集的不同切片逐笔插屏障。
- Specification Gaming　逻辑对象保留原始描述与独立缓存。在独占批次确定后按实际顺序投影，共页键唯一；图内页沿用原批次、拆分裁决、Fence、Use 和堆复用，无临时跨图发布。共享页引发跨队列别名边时先撤销未绑定放置并保留冲突前驱再规划，不让分配器提交命令。错峰复用与独占回退分别核实。
- Reward Hacking　保留错误分支、历史和当前分离。核查已有 GS01～04、GM-10C、物理访问与图内描述回归工具，旧档只用 --pre-pages --offline。未改生产代码生成或公共接口。现有回归无开放疑点，可开始。新增矩阵检查器单独复查后再运行该组。

**新增检查器复核。** 对照上述六项，工作负载值只在夹具和独立预期。检查器按实际对象和目标地址核对 copy、页与逻辑范围，验证控制组命中、强制每个配对的逻辑请求、内容和等待相等，防止用单体替换、跳过上传、改名失效、隐去高峰。故意损坏的追踪按特定原因拒绝，普通配置要求无探针，未见仅靠 assert 的检查。可运行 D1。首次 GPUBackendTester 构建出现 Windows small 宏冲突，仅将夹具参数改名 compactInput。

**D1 首败和专项复审。** out/gm10/d/p1.log、p1/dual-{packed,exclusive}。两组分别放置 4 和 5 个原生对象，实际都为 262144 B。独占两页空洞被常量复用，共页一页空洞被跳过。当前 D3D12MA 的 BlockMetadata_TLSF::CreateAllocationRequest 默认先试较大桶、尾部，最后查当前桶，MIN_MEMORY 先试当前桶。修订前整图统计可能少报常量页，等待前缀可能漏掉常量或空列表。三方只读复核设计与检查器后再补 gphysical.bytes 单字段损坏反例。

六项复审分别核实。硬编码与过拟合方面，所有虚拟申请采用相同策略，精确孔位优先适用于任意大小。应试式开发与跑分作弊方面，探针记录实际分配，显式检查列表位置、常量复制和整块峰值，不隐去重试与空洞。规格投机与奖励操纵方面，逐配对整图物理占用仍要求严格降低，保留首败及原配置全部回归，加入汇总少报和块多报两种负例。无其他配置、生成器和提交权限变化。重新运行完整矩阵与相关回归。

**回归首败。** upload/invalid 中第二笔坏请求在整图预扫时拒绝，导致第一笔暂存未录制，违反 MAT-07D 旧断言。恢复原生目标存在性预查，统一在每笔录制前 ResolveBytes(BoundRange(...)) 校验逻辑及真实边界，未改旧夹具。适用所有上传，首笔仍须录制、整图仍须零提交，原哨兵和重试须成功。六类专项复核无按测试分支、绕过边界或放宽。

## D1 实测

工作目录 out/gm10/d。使用 RelWithDebInfo GPUBackendTester，CA_SHADER_LIFETIME_PROBES=ON，probe3 构建主体，probe4、probe5 分别重编 D3D12RenderBackend。python -B -O Tools/check_graph_buffers.py --results out/gm10/d/p3 --probes，再追加 --offline 按原始记录复核。30 个隔离进程，17 个生产输入、11 个只切换普通 Buffer 页策略的同数对照、2 个提交前真实损坏。v2-upload 的 invalid、create、map、direct、compute、signal、prefix、sync-prefix 均通过。p1、p2 与首轮 upload 是历史证据，首轮不含 gphysical，不能当新格式重放。

|输入|独立逻辑目标|同数独占 → 共页的整图放置 KiB|普通 Buffer 屏障|
|---|---:|---:|---:|
|80 B|1000|64000 → 128|1000 → 2|
|256 B|1000|64000 → 256|1000 → 4|
|1028 B|1000|64000 → 1024|1000 → 16|
|124 B|257|16448 → 64|257 → 1|
|137 B|73|4672 → 64|73 → 1|
|密集读取|65|4224 → 192|130 → 4|
|跨步长和部分覆盖|4|256 → 64|11 → 5|
|错峰|7|256 → 128|16 → 8|
|双 UAV|4|256 → 192|8 → 6|
|双队列和超页|7|640 → 448|18 → 10|
|绘制|6|384 → 64|12 → 2|

每行包含常量在内的实际块，非底层 D3D12MA 整个堆、驱动占用或虚拟容量。独占与打包的暂存申请、有效数据、独立身份、复制次数及提交边界不变。四组单体与分散组载荷一致。上传组没有消费者，不声称直接读回该组。另用计算逐字校验及 4096 像素绘制核验。双队列普通目标峰值 512 → 320 KiB，两次等待生产、消费前缀相同。双 UAV 旧首败的 256 KiB 经通用放置修订实测 192 KiB。错峰两阶段各自合并并复用同一 Heap 区间。上述对照没有撤销重试，不推断其他图的碎片、耗时或吞吐量。跨队列冲突保留分支由规划器测试覆盖，未在这 11 对中实际触发 gpin。

## D2 增量专项审查

交付复审提出间接边与越界反例两项，三方前审复核后实施。对照原任务和 D1，未缩小范围。换用无关独占资源、错峰顺序或反向队列均按实际边处理。Hardcoding 与 Test Overfitting 复核 HasPackedBuffer 和 NeedsPageIsolation 仅取本图物理页及端点队列，不按样本、数量或资源名决策。Teaching to the Test 与 Benchmark Gaming 复核原 Build 与 Order 间裁决，补无共页、第三者共页和同队列反例，仍按所有实际物理申请和等待核账，保守隔离可能牺牲可复用空间。Specification Gaming 与 Reward Hacking 复核错误录制真实参数与相邻切片、零提交、合法前缀和恢复。未改输入或生成器。若无序表变更造成坏请求落在物理页外，新检查器须主动失败。保留对照和失败记录。无开放设计疑点，进入受影响复测。

**复测。** probe6 编译后，p4 及 p4-recheck 用相同参数复跑 30 组，所有表内数值与 p3 一致。badcopy 底层页 228 B，目标长 76 B，第四笔从 72 写 8 字节，前三笔 gcopy 与逻辑区间逐个相符。badindex 底层页 168 B，目标起点 96 B、长度 32 B，视图偏移 4 B，从第 2 个零基索引读取 6 个 32 位值。两次均越过目标末端 4 B 且落在邻居内，实际拒绝、零提交并重试成功。p3 不含新增错误参数证据，不使用新版检查器验旧错误日志。

**回归记录。** 目录名前缀 v2- 为 probe5，v3- 为 probe6。下列命令均用 python -B Tools/<名称>.py --results out/gm10/d/<目录>，有模式的工具置于脚本名和 --results 之间。新增 check_graph_*、retention 同时用 -O。保留真实负例，GS04 的 controls 中故意损坏、等待丢失与缩减失败属于校准，未计为重放成功。

- v2-c check_graph_constants --probes 10 组。oldc、oldc-off 分别用 --pre-pages --offline 核验 out/gm10/c/p2 --probes 与 ordinary。
- v2-physical check_d3d12_physical_buffers，v2-a check_graph_allocations --probes，v2-blocks check_graph_blocks --probes，v2-retention check_d3d12_transient_retention，v2-memory check_gpu_memory collect --backend d3d12 --suite regression。分别通过物理绑定、29 组描述、37 组扩块、4 条保留轨迹及 22 个负例、三类开关对照。
- v2 与 v3 都运行 alias check_gpu_alias_handoffs、gs check_gpu_sync、queues check_gpu_queue_dependencies、replays check_gpu_sync_replays、upload check_d3d12_upload_pages probes。双端 24 个布局、2 边界及 D3D12 16+4 别名，双队列和隔离回收、36 依赖、16 固定加 16 重放及校准合计 51 进程、8 上传探针均通过。v3-alias/legacy 的 20 次 TestGraphAlias 均强制通过 TestAliasPlans，实际间接边裁决和两个错误参数核验经 d_delivery 独立复审关闭。未注入真实设备移除。


**普通配置。** 恢复 OFF，build.bat --offline-fetch --with-tracy --no-configure --render-fixtures，normal1.log 为 BUILD SUCCESSFUL。ordinary 用同一入口不带 --probes，17 组和离线复核通过。off-c 常量 4 组、off-retention、off-gs --normal、off-memory、off-b 32 组、off-a 21 组通过。evidence 下 first-attempts.zip、buffers-on.zip、buffers-off.zip 保存专项首败和复测原件，校验解包逐字节相同。其他回归保存日志与摘要，原目录见 out/gm10/d。

**放行。** d_delivery 最终独立复核普通与探针构建、重放及校准、原始日志、二进制身份及三份压缩包 1089 项和 34 条清单，前述两处已关闭，无开放阻断项。
