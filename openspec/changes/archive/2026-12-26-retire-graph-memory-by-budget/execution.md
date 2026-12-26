# GM-10E 执行记录

基线 a673ab67。北京时间 12 月 27 日 04:00 前预定交付。GM-10D 和 GM-04 均已归档。复用当前 PC RTX 4070 Laptop，已有两端离屏、分立 Direct/Compute、Vulkan 实际设备族 0/2 的实测记录。所有实验以同次日志核对适配器和域。

## 实验前审原案 E0

固定同一适配器的自然提交。D3D12 沿用 TestTransientRetention large/small/zero/mixed 原图，补间隔观测：大图提交、释放调用方、等待自己的完成点、只读取两次、在不同槽提交一个只有外部目标的图、再读、下一次同槽、复增，跟踪真实存活物理对象。Vulkan 用旧槽暂存和临时图目标，交错另一槽做只有外部目标的图，随后再申请并全量读回。加入两个不同尺寸的突发、缓存命中、空闲高水、低水及再次高水，用实际可用队列门控一条并让另一条完成，再解锁验证原值；隔离子进程复用已有部分提交、未知信号、旧代测试。自然预算和显式隔离注入 high → between → low → unknown 单列。普通模式及详细统计均由生产维护入口自然推进，验收前完整重复普通配置。

追溯后端实例、域、实际槽周期和完整队列集合；区分完成证明、解除视图、账本凭据、native 归还与分配器缓存。核对可释放、不可释放、前后快照无副作用、同槽不双退、共享堆计数、零目标、退出为零，写入/读回身份和所有字节。裁剪受工作量上界、高低水门控、真实域及未知降级约束，独立验证至少一个已完成候选实际被释放、另一个在途候选不释放，低压重建及稳定小图复用。不得通过 WaitIdle、读取统计、复位全槽充当提前释放。保留自然实测、故障注入、全部失败；破坏代际、完成和归还账需拒绝。普通构建验证相同读回及真实内存路径，压力信号受控测试另列。
## 面向测试用例编程专项审查 · 设计

与 E0 对照，e_inputs 指出采样触发、提前读回、未知预算与无完成信号混淆，e_criteria 指出旧检查器写死同槽、只有无关图成功不能证明其内存已归还，e_pre 指出同步/borrowed 生命周期、UMA、跨 heap 和隔离。E1 保留原始判据，分开原生分配、页缓存和原生堆的见证。

- Hardcoding。旧四槽、250 MiB、两个暂存页仅作历史样本。2 MiB 来自两端已有每槽缓存预算，门槛按运行时域预算及实际页形状计算。
- Test Overfitting。替换图名、尺寸、无 Shader 缓存、只走一个提交池、只触及一个实际队列仍按本周期证明推进。错误代际、未确认信号始终隔离。
- Teaching to the Test。两次统计读取与维护分开，前后真实有效图从公开入口提交；读回、整槽重置和最终排空单列。
- Benchmark Gaming。核对等量图、再分配/释放及维护成本，真实预算、未知与受控输入分别报告；预算波动不允许减少有效工作。
- Specification Gaming。逐项核对图内物理归还、独立暂存、可复用页、底层堆和原规范旧记录。多域各自查询，未启用扩展不能冒充真实压力。
- Reward Hacking。旧格式显式隔离；篡改代际、归还时间/缺失、当前占用与历史要拒绝。GPU 实际出处、可重放输入、原始首败全部留存。

E1 的实现按域与真实生命周期拆分，前审复核后开工。
E1 由 e_inputs、e_criteria、e_pre 独立复核通过。旧版先用现有普通构建留相同输入基线，随后实现。实际硬件只宣称观察到的域、完成与自然压力。
**E2 增量专项。** 同步缓存旧设计可能持有图内已失效 view；记录并暂停受影响部分，E1 独立工作继续。e_pre 审 E2 所有权、锁无重入、回滚和反例；e_inputs、e_criteria 审实际实验，追加三个同时可命中的共享/不共享组合、旧 B 存活时创建 B′、用 native 生命周期次序区别句柄复用，临时/混合像素与接受 raster 前缀区分。Hardcoding 与 Test Overfitting 查任意附件数、顺序、尺寸和所有者；Teaching to the Test 查正常同步缓存实际命中与准确失效；Benchmark Gaming 保留命中及尝试次数和全部工作；Specification Gaming 不允许清全表或者按 hash 等同；Reward Hacking 保留故障、缓存和输出原证据。旧合同无降级。
## 面向测试用例编程专项审查 · 实现与验收前

E1 当前生产路径为 D3D12 的 AcquireGraphSlot → MaintainCompleted → TryRetireStorage / IsIdle、实际 CPU 租约和两条 fence；及 Vulkan 的 RetireDeferred/同步完成/借用与 ReleaseCompleted、实际页所在 heap。采样独立查询。图资源在原 owner 归还，未改提交状态、图间屏障或单槽租约的公开接口。异常/未知与设备退出分别检查。

- Hardcoding。裁剪读取真实 adapter/heap 与页对象；常量为全域通用比例和既有页预算，运行时未识别测试尺寸、图名、模式或压力用例。Observe 在普通版直接返回原生样本。零预算、UINT64_MAX 和奇数边界用独立算术对照。
- Test Overfitting。两端遍历所有实际槽、轮转裁页、处理同步及异步与非首个域；不同尺寸/次数/样本顺序共享生产代码。统计未启用时仍维护独立生命周期序号。
- Teaching to the Test。前后两次读取不推进；异槽提交、真实围栏与实际分配/归还对账。probe 仅替换采样值或门控实际队列，归还由原提交入口决定，普通版复用全部自然工作。
- Benchmark Gaming。记录每次提交、等待、真实裁页和重建；两种采集明列、工作量相同。原图全部像素/输出在窗口结束后复核。缓存命中、重建与失败单列。
- Specification Gaming。历史 current 的需求值仍可读，storageRetired 单独指该周期的原生存储是否已经归还，当前临时物理字节与历史分开。未知预算与未知完成走不同分支。D3D12 WaitIdle 独立清图引用，读回不能替代提前归还证据。
- Reward Hacking。旧格式仅离线显式选择，保留 4 条 GM08B 与 GM04 原轨迹以及旧被新格式拒绝记录；新核验追踪真实 owner/slot/cycle、当前活分配、驱动预算来源及负控。实验前审已核对，E2 未实测部分独立复核后再放行。
**E1 首轮。** 旧版 same-work 4 条 GM08B、22 负控通过；新 ret1 4 条、24 负控通过。cache-probe 共24个进程，四个 Vulkan gate 运行观察到旧 A 在 gate 中保活、B 在 gate 打开前退休；Vulkan 的 device-local Buffer 读回要求 graphics 拥有，原夹具在 A 的 Compute 写之后直接读回，四例于内容验证明确失败。保留各自原件。按已有 SyncLifetime 的读取契约，在最后一个测量窗口之后，两端执行同一份 Direct 镜像读取、等待自己的点，然后对原件和镜像都验证全部字。新增的 Direct 提交不计作回收或时长窗口，原四个步骤、gate 和输出要求保留。stage1 离线证明查找漏传 select 的事件类型导致 TypeError，已修正为精确 vretirestorage 标签。保留首轮，比对复测。不将首败计入通过。
**E2 实现专项复核。** 所有图内/混合附件和 deferred 均归执行器，销毁 framebuffer 在实际图内 view 销毁之前。稳定外部同步缓存以完整有序 views、renderpass、宽高判等，hash 仅作桶索引。外部 texture 或交换链的所有者先让实际 view 对应的缓存注册失效，再销毁 view。回滚使用该次实际插入的原生 handle。该路径对所有相同所有权的合法输入通用；同组三次命中、共享依赖精准失效、无关原项命中、已接受前缀、真实像素和旧 rollback 均有独立检查。按六类红线复核无按样本命名/尺寸决策、无压力采样触发、无以缓存清空冒充定向失效。
E3 修订经 e_inputs 与 e_delivery 独立核阅。源码核实原窗口释放不持提交锁，等待 GPU 不能保证无关 CPU 录制结束。按真实 owner/旧 view 精准失效：Hardcoding、Test Overfitting 查所有窗口、类型与生命周期；Teaching to the Test、Benchmark Gaming 查同后端已有无关原生 framebuffer 仍命中、真实窗口采集与全部像素；Specification Gaming、Reward Hacking 查 resize 和 release 均有非空的真实依赖，未取得的 swapchain view 不强求建过 framebuffer。删除无关缓存/强制全局等待不能满足原始目标。保留整机退出清理。首轮 fixture2 因 GraphCacheBudget.h 被包含在夹具匿名命名空间导致 Main.cpp 后续类型遮蔽，已将包含移到翻译单元顶层。
**同量开销。** 相同 D3D12 GM08B mixed 36 图，旧版与 ret1 均出现 24 次图内原生分配及 24 次归还。四个大图后的图内存活峰值由 1,280 KiB 降为 320 KiB。锚定的主分配器原生堆仍为 8 MiB。实际 GPU 两端还有反例表明旧图虽已等待完成，单纯读统计两次仍保持原生存储；后继异槽提交才使其退休。自然采样 DXGI 返回 local/non-local、Vulkan 驱动扩展返回两个 heap 的数据。该机暂存实际只占这些系统域之一；多域策略与整数极值另列纯算术验证。
**第二次门控复测。** cache-p2 的两端自然/压力 16 组完成。窗口后的镜像 Dispatch 确实选 Direct，但显存所有权从 Compute 回到 Direct 时两端均额外发出 Compute 交接。轨迹记录 Vulkan g=5 先 signal Compute=2 再 signal Direct=5，D3D12 同样为 Direct=5、Compute=2。夹具断言 Direct 消费后不得含 Compute 信号，误拒了真实完成集合。已改为必须有 Direct 消费完成点、所有已提交队列均有信号、等待完整集合、读回原件与镜像的全部字节；实测窗口及禁止在 gate 前回收的要求保持原样。首轮与修订前复测各自留存。
E2 首轮 fb1 的两组常规验证通过。rollback-0 原始 g=7 命中 A/B，独立两通道实际先成功创建 C/D、后在 B/A 故障；检查器假设源码定义顺序，误将成功项认作 B/A。修正以实际 pass、附件、故障序号、创建/归还身份核账，恢复分别重建两组合并全幅验证。该修订不允许少做任何一次原定工作。E3 包含新旧两代窗口创建/呈现/消失的独立见证。
门控镜像 P3 已由 e_inputs/e_criteria 再次对照实际两端轨迹复核。独立核验追加末图 Dispatch 命令缓冲与真实 Direct 提交关联、Direct/Compute 时间线点对齐，以及同 g 的 signal/wait 交接；D3D12 的槽本地交接受独立 fence，Vulkan 使用队列时间线。删除 Dispatch 或改单个镜像 Compute 值的副本须拒绝。镜像不计入前四图提前归还。
真实同量 Vulkan GM-04 暂存轨迹各 14 图，在获选槽完成、另一槽随后提交的 4×20 MiB 连续突发观测点上，峰值从 160.125 MiB 降到 80.125 MiB。两版本都创建 18 个暂存对象；最后一次提交后的累计归还为 8 和 12 次。GPU 未结束的重叠工作集不能据此减半。DXGI 与 VK_EXT_memory_budget 此次自然压力未达到高水，受控试验不能当作系统内存耗尽实测。
**E2/E3 探针实测。** fb2 两种普通图、零提交回滚和实际光栅已提交前缀共 4 组通过。wsi1 真实创建窗口 263×193，呈现并逐像素读回 203036 B，公开 resize 至 315×231 实际重建并呈现，随后再次呈现读回 291060 B。两代交换链依赖分别在对应 view 之前销毁，两个边界之后 A/D 仍命中原 framebuffer。真实 resize 与最终释放分别有非空的旧依赖；并发 CPU 危险依静态所有权及锁顺序审查，未把同一串行 WSI 过程作为并发重现。
**裁剪及再增长。** cache-p3 24 个探针进程全部通过且独立离线复算。两种输入顺序、保留相同提交/读回，D3D12 均因受控压力裁掉 384 KiB，其中新常驻页的累计创建量分别较自然运行多 128 KiB、64 KiB；Vulkan 分别裁掉 512 KiB、1,408 KiB，本轨迹内累计新建容量与自然运行相同。首次高压 D3D12 有 28 张、Vulkan 有 9 张已完成候选，两端都只释放一张。第 0 种顺序 4 个回增大图的自然/受控提交中位分别为 D3D12 2.323/1.503 ms，Vulkan 0.792/1.004 ms；等待中位分别为 0.208/0.214、0.285/0.250 ms。此处为带轨迹/无统计的单轮观察，不能归因稳定提速。完整回增次数、临时和常驻创建量、逐提交时长见各组 summary。
e_delivery 独立复查 E3 关闭：旧 framebuffer 销毁序号 95、191、193 分别早于旧 view 的 96、192、194，无关 framebuffer 在 g2/g6/g7 保持同一原生对象；完整镜像/原件与 24/24 成功、E2 4/4、录制 6/6，三个探针包共 2172 项逐字节对应 out。等待普通构建与对照后放行。
**普通验收。** 恢复 RelWithDebInfo、CA_SHADER_LIFETIME_PROBES=OFF。build.bat --offline-fetch --with-tracy --no-configure --render-fixtures 返回 BUILD SUCCESSFUL（497.9 s）。独立核对 GPUBackendTester 与两个后端 DLL 的 SHA-256，普通与探针各有独立构建身份。ordinary 两端各 2 种顺序、统计关闭/开启共 8 组与相应 cache-p3 对照，读回/工作量一致；--offline --reference 再算通过。fb-off 两组、wsi-off 真实 resize/释放及全幅输出、off-stage 13 组、off-fail 混合和真实窗口通过。原命令 record2 用错 CLI 的位置参数，保留 usage 错误；record3 用正确 root 重跑 6 组录制/前缀通过。
**最终放行。** off-ret 4 条轨迹、24 个负控，旧前缀与错代、8 项上传故障及普通双端 GS 签名通过。独立交付复审 e_delivery 核实 5 份压缩包、2470 个成员与 42 组清单双哈希，普通/探针各自二进制、每个首败、两代窗口、队列证明和流程无开放缺陷。归档时保留同一 PC、单实际上传域、未自然触及高压与并发录制边界。

**整批复审修订。** 对照 b488d716 的交换链契约，归档时只写出 framebuffer，遗漏了所有引用旧视图的缓存均须先失效的原要求。归档 delta 与主规范已补回；本次实际 resize 证据覆盖 framebuffer、窗口 view 及无关附件仍可用。其他未来缓存也受该规则约束。
