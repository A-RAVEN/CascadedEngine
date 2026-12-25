# GM-06C 执行记录

北京时间 12 月 25 日 17:16 开始。目标 12 月 26 日 01:00 前完成，包含全批复审。前置 GM-06B 6ca985e8。

场景前审 m6c_subject、判据前审 m6c_criteria 各自只读核对。原独占约束排斥合法共享，已用完整 MODIFIED 增量区分。人工 UAV 共用无法证明生产入池，读回又可能排空队列，故分开真实门控和读回。补充失败后再申请和槽退休证据，排除仍持有图引用等混杂。独占、packed 和 Mesh3D 旧检查不证明共页，按设计 v2 分列采集，新增物理分配、累计事件、实际策略及第 37 帧跨策略判据。

17:23 双方独立复核同意固定 v2。OpenSpec strict 通过，apply ready 15 项。单队列折叠按生产函数值例标注，跨队列看真实映射与提交。

实现使用设备代际内的 PersistentBufferPool。主分配器明确关闭 Tight Alignment。VirtualBlock 以 819 个单位管理，按单位索引乘 80 定位。切片的共享引用指向页内 BufferStorage，控制块保留 Lease，析构顺序保证先归还视图，再释放切片。图仍用 GM-06B 的代表句柄建依赖，所有逻辑句柄在执行槽独立保活。池没有队列、Fence、状态发布或 WaitIdle。失败封存现有池，关停在原有排空和槽释放后解除后端引用。统计中的 bufferPooling 表示初始化策略，sealed 表示故障封存，pending 来自各执行槽引用的并集。三轮工作量的 Buffer 屏障和队列等待取原生记录点在 baseline 到 drained 间的计数差。首次 c-render 的用量标志不能直接转 unsigned，改用其 MaskType 后 c-render-fix、c-policy 均编译成功。

c-tester1 编译时队列夹具 RunGated 尚未写完。c-tester2 已可执行三轮对照，c-dev-persistent-pool 9 进程通过，逻辑 80,000 B，对应独占 65,536,000 B、共页 131,072 B，另有 packed 131,072 B。仅作开发期记录。

c-tester3 夹具接线后，c-try 的 pooled、exclusive、growth 原生通过。另两例未通过。signal 首次只提交一次，既有阶段 3 注入要求多次提交，实际成功不计故障覆盖。改用真实 Compute 读与 Direct 传输写，要求 Direct 信号失败且 Compute 前缀可查。rebuild 缺既有视图探针环境，工厂返回空。补齐 CASCADED_VIEW_CASE 和 CASCADED_VIEW_RUN 后 c-view/rebuild 原生通过。保留两个原失败退出和原始日志。

c-tester4 后 c-signal-test/signal 触发三次提交，Direct timeline=1 value=2 ok=0，Compute value=1 ok=1，提交掩码 3、信号掩码 2。故障页 1 封存，再申请 page=6 pooled=0。随后才有 drain 和 retire。

同一组二进制的 c-final-all 双端 28 进程、c-final-persistent 双端 12 进程、c-final-persistent-pool D3D12 9 进程均通过，三套 summary 和 c-final-controls-offline 复算通过。原每端 42 + 24 个负控，新增 21 个共页负控逐一拒绝。三模式每组 47 详细快照、关闭统计计时及逐字 GPU 验证分列。每组共 7,803 次写入、390,000 个有效字与 30,000 个失活哨兵。冷建 main/local 实际增量 65,536,000 → 131,072 B，1,000 笔变为 2 笔。packed 1 笔同为 131,072 B，单列。第二轮新旧并存 163,840,000 → 262,144 B，其中共页待回收 120,000 B。排空后页和目标均为零。上传组各有 7,803 条 Buffer 屏障，纯 Direct 各 0 等待。验证组 74,127 → 66,351 条屏障。关闭统计的三轮千对象创建 CPU 总和中位数 226.17 → 0.42 ms，整批更新提交调用中位数 75.75 → 2.94 ms，完成等待 0.003 → 0.751 ms。该采集包含诊断构建计数与执行槽回收，不能推算一般帧时。后续 c-view-labels 仅给 TestDeferredGraphQueues 的池专用验证对象设置视图标识，保留三轮采集的二进制指纹以区分。

c-view-labels 编译成功，c-final-hashes 记录可执行文件、后端、Shader 和项目程序集 SHA-256。c-final-mesh/run-yjj8pee8 六进程原始记录和离线复算通过。每进程 105 帧、每帧 1,000 个类型化 Draw，第 37 帧非背景哈希 7346525848951370867。D3D12 两策略的四组原生目标记录各 1,000 条，独占分别 1,000 笔，共页均 2 笔，提交计数与原有写入量保留。开启分配探针、关闭 GM-01 统计，wait/skip 的冷建对象总时间 345.34/345.81 → 22.59/19.98 ms。

c-final-pool 五组原生与离线通过。受控 TestDeferredGraphQueues 的真实对象 A/B 在页 1，基址 80/160，C 在页 821。读回逐字覆盖非零起点、局部 12+4、类型化整元素、79+2 录制失败、双读和双写、直接读回及邻居。用途 34 被拒绝作 UAV，额外 DataSrc、双元素与两个 UAV 独占。g=7 Direct 读 B、C 返回，Compute 读 A 被门控；g=8 Direct 覆写 B 先等 Compute 点 2。两组全程各 41 条 Buffer 屏障，队列等待 5 → 6。无窗口内排空。A 在途及完成未退休期均存活，外部放手且槽退休后释放，原位置由新切片接手，B 的历史与内容有效。各 6 个具名视图票据，3 个定向负控，4 线程并发。增长失败的页 1 撤销、独占回退后页 4 再次入池。信号失败封存及后续独占、旧代 1 拒绝后新代 2 使用通过。

复审 m6c_post 指出同步读回提交后的无证明释放风险，已采纳。v3 经 m6c_subject 和 m6c_criteria 各自只读复核同意固定。关停证据须是再申请之后的排空，源的弱引用不能代替暂存与命令对象的持有证明。读回不占图槽，单列保活。Close 失败通过提交前控制流核对。另采纳宽字符路径建议，去掉 Mesh 探针临时的 ASCII 限制。D3D12MA 主分配器显式关闭自动 Tight Alignment 对所有主分配都生效，在支持设备上可能改变其他资源的对齐开销，未量化该设备差异。

c-final-gs1、gs2 36 例、gs3 24 布局、两项边界和 16+4 旧专项及各自离线通过。c-final-gs4 与首次离线均因内容复算失败。核对 controls/vulkan-wait 和 cases/vulkan-alias-17，差异均为 proof.shader_overlaps 的 Python tuple 与 JSON 解码 list 类型，数据、顺序和判定相同。修复生成 proof 时的表示，保留严格等值比较与原件。

GS-04 初次采集中止于生成汇总之前。修正后 c-gs4-proof-offline 因原件缺 summary.json 不能整套复算。c-gs4-partial-offline 的逐项诊断遇到刻意 early-exit 的 CPU 校准项目缺 gpu.json，改用仅复算实际原生记录的 c-gs4-raw-offline，50 个原生结果一致。此初次目录不作为放行依据，重新完整执行固定矩阵。

c-fence 编译读回补正，c-v3-hashes 记录新探针版本。c-v3-pool 七场景全部通过，离线一致。新增 readback-signal 和 readback-wait 先退休原上传槽，A 偏移 80，实际 Close、Execute 后分别模拟 Signal 失败和成功 Signal 后等待失败。两者均返回空、80 B 哨兵不变。readback_hold 含源、暂存、分配器、命令列表和围栏记录，页 1 封存，新建回退独占页 4。A 保持存活。后续关停 drain 早于 readback_release 及 pool_free。正常路径调用既有 WaitForGraphFence，成功后才 Map 和写入。静态核对 Close 失败直接返回，未对驱动、真实设备丢失、Close 或系统等待 API 实施破坏性注入。纹理与交换链读回独立于本次 Buffer 路径。

c-v3-gs4 重跑完整固定矩阵，四种子、双端 16 例及 16 次原清单重放逐项匹配。共 51 进程，含工具对照。破坏读回字、移除 B→C 依赖、提前退出与缩减校准保留，离线一致。c-v3-phys、views、gs1、gs2（36）、gs3（24 布局、两边界及 16+4 原别名）在线与离线通过，c-v3-upload 8 个探针均通过。

c-v3-all 28 进程、persistent 双端 12 进程、persistent-pool 9 进程及原始离线复算通过。负控 42 + 24 项各两端及共页 21 项全部按预期拒绝。c-v3-mesh 六进程和离线复算通过。最终页面采用 v3 数据。千对象冷建、全量提交、等待三轮中位数分别为 238.62 → 0.64 ms、76.53 → 2.90 ms、0.003 → 0.470 ms。Mesh3D 创建对象 CPU 总量（每策略 wait/skip）295.77/257.98 → 24.27/24.07 ms。门控与上传同步计数、分配量、离屏校验结论与前次相同。

普通版 c-v3-off 将 CA_SHADER_LIFETIME_PROBES 设为 OFF。c-v3-build 执行 build.bat --offline-fetch --with-tracy --no-configure --render-fixtures，退出 0 且 BUILD SUCCESSFUL。c-v3-normal 和离线复算覆盖双端队列与退休共 4 份报告，c-v3-normal-hashes 记录普通版指纹。m6c_post 复核两项修复、215 份探针原生报告、普通版构建与二进制后支持归档。网页 19 个链接检查通过。

放行版本为 c-v3-*。其他目录是排障与修订过程。evidence/manifest.json 含命令、包 SHA-256 和文件数，commands.zip 保存日志与退出码。各包已与磁盘原件逐文件核对。解压所有 zip 到同一新目录，将命令中 out/gm6 替换为该目录，13 条 c-v3-*-offline 均退出 0。未打包二进制、管线缓存或 Mesh 项目构建副本，保留用例输入、命令、运行与采集原件。准备同步 d3d12-buffer-storage 的独占适用范围及持久共页约束、gpu-memory-statistics 的页和切片对账。
