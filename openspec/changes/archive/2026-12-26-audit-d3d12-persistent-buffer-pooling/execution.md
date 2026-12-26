# GM-09 执行记录

北京时间 2026-12-26 14:27 开始，21:00 截止。afdb9849 → 提案 509fc539 已推送并核对远端，保留并行 3D 工作。本轮只执行这一项，完成后本地归档提交。证据根 out/gm09，逐次新目录。当前 PC RTX 4070 Laptop，621.47，检查时约 5604 MiB 可用，E 盘约 2877 GiB。现有 VS 2022、x64-relWithDebugInfo、Tracy，切换 CA_SHADER_LIFETIME_PROBES 后 build.bat --offline-fetch --with-tracy --no-configure --render-fixtures，完成后恢复 OFF。后端显式创建 Direct 与 Compute，运行中核真实队列、设备、代际。离屏单进程，无需登录或外设。

## 面向测试用例编程专项审查（设计）

对照 afdb9849 路线图 A～C、509fc539 任务 1～4 与 gpu-memory-statistics、d3d12-buffer-storage。独立前审 gm09_preflight。逐条核对后采纳到 design.md v3。

- Hardcoding。Plan 按用途、步长、容量和对齐，64 KiB 为现有容量。80 B 仅特定着色器行，变长及不同兼容步长按同一入口核对，禁止用样例准入。
- Test Overfitting。改名、换种子、数量与同长异步长，检查每个对象的命中和回退，遮蔽小众布局的聚合数无效。组内能放却增页仍阻断。
- Teaching to the Test。检查 DeferredGraphsTest 的普通入口，旧宏会忽略选择，增设可验的同轨迹标记。以物理分配、原生提交、完成和内容作证。禁止用模型替换实际。
- Benchmark Gaming。Readback 会排空，移出依赖窗口。分组、分配与归还、采集、验证成本分列。相同轨迹轮换并保留反向结果。
- Specification Gaming。既有 GS 16k 限制与旧按 unit 复算不直接套用。分组只供显式实验，其他组有空间单列，现行判据不变。WaitGraphPoints 不负责回收，受控观察在途、已完成、WaitIdle 收集后及回填，自然另跑。
- Reward Hacking。逐次登记和封存，物理归还不能凭 pending 或 page_close 推断。拒绝断片、错组、改动结果和遗漏成本。
- 封装。仅私有探针约束选页和记录事实，测试使用公开图、资源及统计接口，沿用现有隔离测试门控。状态、提交与 Fence 仍归原所有者。未发现需修改生产契约的依据。实际实验版本另审。

v3 由 gm09_preflight 复核可实施，OpenSpec 严格校验通过。探针 build.bat 首构建成功。普通与探针共享 BufferReplay.inc。首次执行记录对应当时版本，最终判据和交付复核见本文末尾。封装检查覆盖 RenderBackend_D3D12、PersistentBufferPool、D3DBufferObject、GpuSyncTrace 及测试入口。

## 实验前审和冻结

matrix_input 独立审原始问题、输入和混杂因素，matrix_criteria 独立审判据、输入、实际驱动和反例。v4 中同对象局部写只偶尔触及读取首行。v5 将两者限于首行并修 B 回填、门控阶段与 C 小样，v6 配对相同字偏移。C 全部寿命四 tick，小样 6 轮含回填。B 以事件顺序核跨轮回填，门控耗时单列。按 WaitPoints 实现区分零超时 Pending 与有限等待 Timeout，两者均不构成完成证据。混步长 SRV 单列 RA-02，标签是事前属性，末批截尾不按完整周期解释。不同 C 轨迹不能互作步长唯一变量。
两人独立复核同意执行 v6。冻结 out/gm09/matrix-v6.json SHA256 2c81ee77b01e486db8af4642e2ef4d6303f7ade56153ade0bc2134045d0c935d，协议、预算、指令和停止条件见 protocol.md。117 路探针、5 路普通。当前仅开始采集，独立复算与实现专项完成前不能作验收判断。

## 面向测试用例编程专项审查（实现，验收前）

采集中按原始要求、v2、v3 和 v6 逐项审实际实现。第一版逐步调试复算时发现阶段名称和 phase 耗时字段冲突，分离为 phase 与 phaseNs。尚未依据开发检查宣布任何验收结果。

1. Hardcoding。D3D12RenderBackend 的 BufferAudit、PersistentBufferPool 与 BufferStorage 在探针宏内记录实际请求、释放与分组，普通编译无选择路径。Plan、容量、用途约束和 TLSF 均未替换，候选只比较不透明组。BufferReplay 的 20 字只对应 TestPooledAsync 和 TestPooledBuffers 布局，通用写入和读回按描述符。四组、种子、数量、分类仅在 Tools 输入。生成产物为逻辑流、独立分组文件与原始回执，无生产 CodeGen 或配置变更。
2. Test Overfitting。核查 buffer_workloads 和 buffer_audit_check 的换名重放、异步长同长、奇数单位、容量上下界和独占用途。按请求重算，对已知合法用途之外未声明支持的测试输入报错，生产路径未设资料准入。逐实际偏移核兼容与重用，候选组、真实保活和退役由独立回执对账，无静默独占或只比总量。
3. Teaching to the Test。TestDeferredGraphQueues 两种构建共同使用 BufferReplay。真实 CreateGPUBuffer、ScheduleData、着色器 SRV、ExecuteGraphDeferred、WaitGraphPoints 与 Readback，分片详细核对实际绑定、队列、Fence、点、首尾字和邻居。普通与低干扰用实际内容、图回执及分别可用的快照或放置回执，不冒称二者有详细等待链。
4. Benchmark Gaming。轮换、预热、预先定义的输入与分组保持。记录分类、分组装入、采集、分配、回收与验证，阶段起止以事件序列区分。B 受控点与自然释放分开，同一读取的图内交接和跨图等待合并按依赖对而非条数推算损失。
5. Specification Gaming。四组与全部策略、受控与自然、普通及原始回归均保留。分组导致多页与孔洞独立，不能把其他组空间算作同组可复用。主堆与持久分配峰值分开，实际累积数据仅适用于本机合成轨迹。
6. Reward Hacking。新目录、逐进程退出和时间、结束标记、全文件散列，副本一次一改重封并独立检查非零原因。原始结果不改，负例与失败保留。
7. 封装。未改公开 API、BarrierCollector 或状态归属。图执行器照常提交与同步。普通测试器无分组读取和选择，GS 分片仅显式启用。检查时未发现六类违规或封装越界。后续报告、复算修订须再核受影响项。

## 首轮与补证

capture1 全部 117 个进程退出 0，verify1 从原件复算并拒绝九个独立单改副本，首轮不作为逐进程同设备计时结论。完整探针原件 first-replay.tar.xz，1668 项逐文件解压 SHA-256 校验，包摘要 55a3ccb52423882ba7cedba341c22a1bf316535e939bb5680dcd1aec8f05db90。原 RA-02 常规、native 及各自离线复核退出 0。

发现设备字段不足。详细每次能查到 LUID 101008，DXGI 枚举中另有三个同名项。低干扰不能通过机器型号证明相同，首轮证据保留，禁止挑选较快结果。按 protocol v7 用公开设备契约补逐进程身份、非侵入式实际命令回执。gm09_preflight、matrix_input、matrix_criteria 分别复核修改与相同冻结矩阵，要求核对每个身份、真实命令发出、丢失/重复、图序号与实际队列、附加成本。各项意见采纳，不降原门槛。

### v7 实现专项复核

逐项重查新增取证路径。设备值只取实际 QueryExternalTextures，适配器有别或缺字段均拒绝，未按具体型号或硬件号准入（Hardcoding）。判据按流内 kind 与采集角色取用，不由输入文件名称决定覆盖（Test Overfitting）。缓存原生 ExecuteCommandLists、Dispatch 和外部 Buffer 绑定的值，实际命令和目标逐图匹配，不能以重放指令替代真实命令（Teaching to the Test）。只存整数、不持有资源、不变更队列，逐次计入记录和分类成本，所有配对一起重跑（Benchmark Gaming）。保留 v6 全部工作量和门控、实际放置、控制、回退及失败判据（Specification Gaming）。封存首轮并增设改动低干扰绑定一项的独立进程负控（Reward Hacking）。后端记录在既有探针位置，未修改 GPUGraph 公开接口、资源选择条件或同步归属。本轮复核无开放阻断项。后续按全量复算、普通交叉核对和交付复审决定放行。

4.5 换名补测前审。matrix_input 提出单调编号无法检出按 ID 排序，matrix_criteria 指出原摘要含 ID，不能直接比较。两人复核 permuted.json（ad5d37e2376133de55aa2082cd5abe896242c709543b03b8f201ffbee52620b5），40 个唯一新 ID 有 12 次降序，映射后 Cm 小样 221 条事件及角色等价。冻结 4 路详细、同预算，不取计时结论。仅按申请序号、页首次申请、区间、分组、原因和实际读回比较，无任何原矩阵替换。专项复查未修改生产路径或核验器。

## 执行与复算入口

在仓库根，目录名可换。每份采集在新目录中执行，CLI 以进程看护、事件库存、命令及内容核对判定成败。压缩包在同一空目录展开，以下用 out/gm09 指代该目录。构建使用已有的 x64-relWithDebugInfo 缓存、VS 2022 x64 开发环境和 CA_WITH_TRACY=ON。缓存切换及增量命令保留在 ON.cmd、OFF.cmd、incremental.cmd，构建命令和原始日志同名。

```powershell
python -B Tools/audit_d3d12_buffer_pool.py --generate out/gm09/new-input.json --seed 84371
# 探针 ON
python -B Tools/audit_d3d12_buffer_pool.py --input out/gm09/matrix-v6.json --results out/gm09/capture2
python -B Tools/audit_d3d12_buffer_pool.py --input out/gm09/permuted.json --results out/gm09/permutation
python -B Tools/check_d3d12_buffer_pool.py --results out/gm09/regression2 --split-readers --isolated-constants
python -B Tools/check_d3d12_buffer_pool.py --results out/gm09/native2 --native-errors
# 恢复探针 OFF 并编译
build.bat --offline-fetch --with-tracy --no-configure --render-fixtures
python -B Tools/audit_d3d12_buffer_pool.py --input out/gm09/matrix-v6.json --ordinary --results out/gm09/ordinary2
```

离线只需下列命令，不重新生成输入、不启动引擎。报告使用该机 DXGI 枚举记录 adapters.json 中与设备 LUID 对应的名称，换机时须使用该机自己的枚举结果。

```powershell
python -B Tools/audit_d3d12_buffer_pool.py --offline out/gm09/capture2 --negative --summary out/gm09/recalc.json
python -B Tools/audit_d3d12_buffer_pool.py --offline out/gm09/ordinary2 --summary out/gm09/normal-recalc.json
python -B Tools/audit_d3d12_buffer_pool.py --offline out/gm09/permutation --summary out/gm09/rename-recalc.json
python -B out/gm09/normalize.py
python -B Tools/check_d3d12_buffer_pool.py --results out/gm09/regression2 --split-readers --isolated-constants --offline
python -B Tools/check_d3d12_buffer_pool.py --results out/gm09/native2 --native-errors --offline
python -B Tools/report_d3d12_buffer_pool.py out/gm09/capture2 out/gm09/recalc.json out/gm09/normal-recalc.json out/gm09/page.html
```

保留首败。辅助编排在分配异步任务时未取得新存的函数，三项命令尚未启动，核实没有输出后重发。第一次 normalize 将根目录与已含根的路径重复拼接，FileNotFoundError。只修复读取路径后，原 4 条轨迹各 40 个申请、221 个事件、397276 B 的实际读回和全部归一化放置比对相同。normalize.log 和 normalize-fixed.log 均保留。

### v7 结果与边界

capture2，设备标识 101008、厂商 4318、设备 10336，DXGI 对应 NVIDIA GeForce RTX 4070 Laptop GPU。117 个进程，56 个详细重放、61 个低干扰重放，合计 6257 张图、188617 次创建、930839264 B 读回、1144707 条详细事件。verify2 全量通过，负控对工作量、实际绑定、物理页、等待、退休、时钟、分片序号、读回、退出和低干扰原生绑定分别改一处，重封后各进程按具体原因返回 1。详细模式和计时模式逐笔规范化放置一致。归档 gm09-replay.tar.xz 有 1900 个文件，逐项解包散列校验，包 SHA-256 为 67e8a73b0698e148b8147786e39915bbbfe0ba308760fb073f69cd44b5441af4。

- A 控制异对象 20 个窗口，现行 20 个共页依赖，冷热隔离与独占为 0。三路同对象读后写、写后读各保留 20 次。自然异对象窗口 20 次合计分别为现行 9.767/9.919/10.306 ms 与冷热 8.523/8.791/9.832 ms。局部差异未带来整条轨迹稳定获益。等待时间不能从次数推算。
- B 受控收集后长期对象占 10→2 页，累计新增 31→191 页。自然推进先回填时含结果对象的物理峰值折算 20→21 页。按完成状态分开观察，不能把已完成未归还算成空洞。
- C 受控与自然两条中，固定步长 50→58 页，混合步长 52→61 页。分级增加隔离空余，未发现同组可放仍增长。两个子组步长以外的数据也不同，不能由二者绝对差归因步长。原始全范围拷贝与 RA-02 的真实跨步长着色器验证分开。
- D 现行、冷热、寿命、尺寸的自然峰值分别折算 54、55、54、56 页，原生等待各 82 次。独占 1025 页、4 次等待。寿命分离受控收集时更紧凑，频繁回填有额外成本。计时仅 3 或 5 个独立轮次，保留逐轮反向差和进程内外成本。保持当前策略，未给真实游戏收益或页容量最优值下结论。

交付复审一轮修订。发现首版缺整页归还时钟、部分矩阵可能误读为整体验收、部分负控仅报类别，撤回首版相关完整性结论。matrix_input 和 matrix_criteria 复核 protocol.md 离线补正通过。其他发现包括快照累计核对不足、SRV 元组跨代重复可能掩盖错误、累计增页包含首次建批、偶数中位数。采纳，按原件补验。

专项复查。矩阵独立按原实验类别和档位而非轨迹名判覆盖，子集仍可明确 partial。SRV 按每个逻辑对象首次读取的图和真实区间匹配计数，避免只认某个旧地址，累计账与保活核验不删减。归还依据实际资源释放记录，非 drop 推定。负例按运行和事件定位，全部原轮次保留。未改生产路径、分类或计时。无新增样本准入、测试替身、择优筛轮或伪造结果。六类红线与封装仍按原判据复核。

两名收尾审查者分别提出末片顺序、预算与逐布局说明、辅助脚本显式检查。核查 Return 和 BufferStorage 实际顺序，同页末片 free 后释放底层分配再结束 return。matrix_input 和 matrix_criteria 确认新增负控只改副本末页 release 到 return+1ns，仍落在同一 drop 操作内，按包含表头的行号定位，不要求不同线程的无关事件全局排序。新增独立工作集预算核算，协议 v1 peakBound 只描述调用方持有量。B 自然轨迹 193 页的调用方持有量上限与 361 页的独占峰值差 168 个尚未归还的对象。逐排空段保守预算上限 3553 页，全矩阵实际峰值最大 1025 页，均在 256 MiB 内。普通版只确认实际采样点。补正不改已冻结输入。
实现和验收工具专项补查。末片时间条件源于同一资源的所有权而非样本 ID。按工作流逐笔推导保守预算。网页按每个实际布局和用途列出对象、元素、首行 SRV 与逐字拷贝层次，不将其他轨迹着色器外推。去除 normalize、browser 和 cross-check 的裸断言，使用显式失败。保留原件、失败、重试及等量判据。未见六类禁令或接口越界，按完整矩阵复算验证。

## 最终复核

最后一版离线核验为 v9，有效性能采集始终取 v7 协议下 capture2 的完整矩阵。verify-v9、ordinary-v9 和 partial-v9 通过，分别为完整 117、完整 5 与专项 4。11 项单改负控均返回 1，其中末片时间改动被定位到 r001/storage.txt 第 5、6 行。逐图首次 SRV、1712 个详细采样、6262 次整页释放和普通版 192 个对应快照完成核对。regression2、native2 与两份离线复核通过。实际普通构建缓存 OFF，build-final.log 为 BUILD SUCCESSFUL。未修改生产选页或资源同步策略。

网页 docs/d3d12-buffer-pooling.html 的 SHA-256 为 238f66038926dfcd61250d6e94bbb03b3fb161dbfd1d651d1922d2f204b14ea6。初次新增整页时间核对时折叠区域尚未展开，browser-v8 读到空文本失败，改为实际打开后通过。v9 用显式检查且开启 Python 优化，逐一切换所有 117 个选项，核对数字、逐布局数据、阶段数和归还时点，离线桌面及窄屏检查通过。cross-v9 引用了错误的浏览器日志名，按实际文件名及最终换名脚本重跑为 cross-final。网页与复算数据一致，15 个分别删掉一条轨迹的清单均只能判为 partial，拒绝对子集出完整报告。未丢弃首败或修改 GPU 记录。

逐项交付复审 gm09_delivery 核实首轮问题修复。整轮执行验收 gm09_final_accept 与实现回归 gm09_final_code 独立检查原目标、完整变更、程序和原始记录，并复核 v9 关闭本轮所提问题。两者均支持验收与归档。证据限于本机离屏合成轨迹。跨设备、其他容量和预测式在线策略均未验证。

解包 gm09-replay.tar.xz 和 support.tar.xz 至同一空目录即可使用上面的最终离线入口。first-replay.tar.xz 是单独保留的首轮原件，建议另外解包，不能与最终数据混算。support.tar.xz 共 504 项，含两轮普通采集、换名、原回归、构建记录、辅助检查和原始失败，包 SHA-256 为 30c896377d5042f1f878e7dcff1e17c3551427c384ced57a6e8533475782342d。三包均已逐文件解包并比对原件。采集源指纹以各轮实际版本为准，后续补正只涉及离线检查器、预算预检、文档与报告。
