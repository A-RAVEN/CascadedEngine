# GM-10C 执行记录

## 面向测试用例编程专项审查 · 设计

原始目标为双端共页且保持所有参数、同步和读回。对照 16248095、GM-10B、MAT-07D 和两份 delta，原稿未细化队列兼容、临时计数与旧断言迁移，已在设计 C1 补充。
- Hardcoding　首次批次、实际队列、CBV 256 B 对齐和上限有独立依据。64 次、80 B、4 B 只为复现。
- Test Overfitting　更换布局、页末、超额和跨队列读者仍经同一页规划。检查第二份晚读时全页不得早退。
- Teaching to the Test　从常量快照到实际绑定再到全字读回，禁止只查页数或最后输出。
- Benchmark Gaming　旧策略仅在探针对照。计量冷热、临时容量及复制和屏障，保持原派发和读回。
- Specification Gaming　核对原生对象与实际偏移。旧 UploadPageRangesTest、UploadPageProbeTest 和别名检查中的独占假设须改，单项与历史判据保留。
- Reward Hacking　反例包括拷贝归零、错绑、漏记临时分配，保留首败。接口限于后端私有能力和公开测试入口。
三份独立前审均要求澄清误判风险。C1 已吸收，复核前暂停实施。

C1 复核三方通过。输入为 80 B 结构化 Buffer、4 B 常量及布局变体。保留常量专属创建/映射故障、实际临时共页检查。设计专项未发现剩余阻断项，可实施。

## 面向测试用例编程专项审查 · 验收前实现

对照 C1 与 16248095 差异，GPUResourceBindingInstance、GraphAliasExecution、GPUResourceStates、GPUGraphExecutor、MemoryManager、原生测试、Shader 模板及 Python 核验工具已检查。未改公开接口、生成器或生产配置。
- Hardcoding　生产容量来自 D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT，单视图取 D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT 与 256 对齐。4、240、256、272、16384 与 65536 B 进入同一规划，样本形状只在测试和独立预期中出现。
- Test Overfitting　按首次批次与初始化队列做降序最佳适配。每份快照分配、每页一次放置，触及每批读者。换名或同名多个快照、第二份延迟到 Compute 仍按指针与实际用途处理，别名重试保留计划。超额暂存按空闲长度复用，纹理与普通超额沿用原独占行为。
- Teaching to the Test　实际 Map、Unmap 写区、CopyBufferRegion、原生 CBV、根表绑定和提交顺序串联。独立 Slang 模板仅写出参数数组。每次派发检查全部有效字，Python 重算结果摘要。MAT-07D 两条混合用例继续保护纹理、读回和故障。
- Benchmark Gaming　同构建探针独占对照只改变两端分配。统计真实槽域、放置、常驻与超额，保留映射、复制、转换、等待及全字读回，独立普通配置复跑。无计时收益主张。
- Specification Gaming　一个物理页一对转换，每份快照各自范围，末端不足换页。原生页状态归执行器，别名交接沿原 Use、Order 和批次屏障。专属故障仅探针版，晚读反例为生产规划函数输入，和在途检查区分。
- Reward Hacking　历史离线格式显式启用，新轨迹缺失不回退到旧检查。每组新目录，拒绝地址归零、交换、缺副本及漏记临时创建。未发现未决特殊路径，可开始实际核验。运行偏差须保留并复核。


## C1 核验记录与复查

北京时间 12 月 26 日 22:30 为本项预定截止。路径均相对 out/gm10/c。probe1、probe2 构建成功。probe2 为最终测试夹具加上实际槽域 allocations/allocated 后的探针版。p1 误将虚拟规划容量当作物理申请的下界，首败保留。复核 MemoryManager.cpp 中 aliasBytes 来自真实分配，而 aliasVirtualBytes 来自规划容量。按同一批次所有输入和常量同时存活、一页实际只计一次，改成核验实分配精确等于共存物理页之和且不超过规划容量。该数是每轮提交时共存用量，含该槽已保留的空闲上传容量和全部临时分配，不等同于累计创建、整机显存或驱动驻留。各轮 createdPages 与 reusedPages 分列，独占基线无共享尾部。原始目标、密集组必须减少、每份内容与工作量判据未变。

python -B -O Tools/check_graph_constants.py --results out/gm10/c/p2 --probes 完成 10 进程。4 槽各首轮和第一次同槽换种子读回，64×80 B 结构化输入带 64 个 4 B 常量，常量目标 4194304 → 65536 B，包含输入的物理图块 8388608 → 4259840 B，整组上传 4259840 → 65536 B，临时 2162688 → 0 B。映射和常量复制各 64 次，转换 128 → 2，队列等待均 0。33 份 240/256/272 B 布局两端各从 33 页到 1 页。133×16 KiB 两端各从 133 页到 34 页，其中上传常驻 32 页、额外 5 笔共用 2 个临时页。两份 64 KiB 各自满页保持 2 页。常量创建、映射故障零提交，失败槽重用后完整内容正确。p2/summary.json 保留逐份哈希与五个拒绝反例。

GS-04 轨迹同样经过 GS-03 的常量检查。新录制 schema 2 强制逐份核验，schema 1 旧档在离线时按原判据，含新事件的记录不得冒用旧格式。未按样本选择生产路径或删减矩阵。当前固定矩阵和旧记录补审分开报告，旧档不计本轮实际运行。

## 回归与历史兼容补审

下列命令以工程根为工作目录，均加 --results out/gm10/c/对应目录。日志为对应目录同名 .log。MAT-07D 与 GS 实测覆盖原始在途阻塞及部分提交，晚读者/同页多队列别名使用 TestConstantPageHistory 直接调用生产规划函数，未将该构造输入宣称为真实 GPU 上的同一页多队列延迟。

- python -B Tools/check_d3d12_upload_pages.py probes 对应 upload 的 8 类故障、门控与前缀全部通过。python -B Tools/check_gpu_memory.py collect --backend d3d12 --suite regression 对应 memory 的三组开关配对，TestGraphTransfers 含 TestUploadPageRanges 混合纹理与常量哨兵。
- python -B -O Tools/check_d3d12_transient_retention.py 对应 retention 的 4 条轨迹与 22 个反例。混合负载 24 次物理创建，24 次释放。
- python -B Tools/check_gpu_sync.py 对应 gs 的两后端跨队列与退休。python -B Tools/check_gpu_queue_dependencies.py 对应 queues 的 36 组。python -B Tools/check_gpu_alias_handoffs.py 对应 alias 的 24 个布局、两条边界和 16+4 旧场景，检查同页两笔复制与实际读者。独占断言改为每页唯一转换，按每次真实 dispatch 核对地址、范围和提交顺序。
- 两名实验前审另行复核口径与历史输入，发现矩阵根与单例 schema 可能混用。修订后根、各组与子目录版本必须一致，单项也校验 schema。混用 cases、replays、controls 的三个隔离元数据反例由 verify_matrix 拒绝，见 mixed-schema.log。未更改历史文件。跨版本目录直接再执行受环境版本检查限制，原始程序可作为独立输入。
- 历史兼容补审均以 python -B Tools/工具名.py --offline --results 旧目录运行。check_gpu_sync_replays 使用 out/gs/s4e，check_gpu_alias_handoffs 使用 out/gm10/b/gs --pre-constants，check_d3d12_transient_retention 分别使用 out/gm8/b-normal --legacy-format、out/ra02/retention4 --exclusive-format，见 old-*.log。四份结果只说明历史格式核验通过。

GS-04 新版 python -B Tools/check_gpu_sync_replays.py --results out/gm10/c/replays 固定 16 组、16 次回放及反例校准共 51 个子进程，summary.json 完整。controls 下错误字、删除 B 到 C 的等待、提前退出和缩减过程刻意产生失败，核对签名及原因，正常样本与重放通过。check_graph_constants.py 的 controls 在内存副本上分别将非首项目标或源偏移置零、交换两个消费者、删除一次复制、抹去临时页创建，必须逐项拒绝。保留原轨迹。

普通配置运行命令为 ./build.bat --offline-fetch --with-tracy --no-configure --render-fixtures。普通配置下用 python -B -O Tools/check_graph_constants.py --results out/gm10/c/ordinary 运行四个真实负载，独占与故障开关只允许探针版本。普通回归目录 off-retention、off-gs、off-memory 分别对应同名探针命令，check_gpu_sync.py 增加 --normal。

复审补充取证工具。check_graph_constants 新增 --offline 重算入口，在线与离线同时严格核对原始参数、构建哈希、四份日志和进程报告。离线仅比较既有 summary，禁止重写，所有原始内容和反例检查保留。对照六项专项，未按样本选择路径或豁免缺失输入，未修改负载、实测值、生产实现或通过条件。

normal1.log 以 BUILD SUCCESSFUL 结束。普通版四个工作负载、4 条退休轨迹与 22 个反例、双后端常规队列与退休、三组开关配对都通过。另用 --offline 在 p2 --probes 和 ordinary 复算 10+4 个工作负载，核对原配置、报告及内容哈希。evidence/constants.zip 原样保留 p1、p2 和 ordinary 共 124 个文件，逐一比对通过，SHA256 为 30d175fbfd0e4c4f5e183554c73459a908b8a8f214297c48bd4a7db7eeb2d43b。其余日志副本与来源散列列于 evidence/manifest.json。GS04 使用 --offline 读取旧格式。旧清单跨版本回放可用 --replay 指定 program.json 并带 --api，原目录直接 --replay 会被版本检查拒绝。

独立交付复审 c_delivery 核对探针原件 112 份报告、GS04 新旧两代记录、普通构建与 22 份报告，普通四组 1160 份输出哈希和探针版逐份相同。核实 124 个打包原件与 22 条清单散列，六项禁令、封装、同步和验收无开放缺陷，支持归档。未单独在真实 GPU 注入同页多队列延迟。
