# GM-07B 执行记录

2026-12-22 22:59（UTC+8）起，基线为已归档的 GM-07A f1d6c5e2，目标 2026-12-23 03:45。

## 前审

- gm7b_subject 先独立分析 D0、K0、K1 题面，指出同堆不等于重叠、绘制对计算的等待不能代替交接、常量也占空间、单次派发只有一个输出。核对着色器和执行器后采用大 A、外部 X、两次派发和独立像素证据。其关于零等待覆盖的初步疑问经核对已排除，非零等待仍需处理合并与前缀。
- gm7b_criteria 核对提交合并、常量队列、局部信号失败与图尾点的差异，提出按实际顺序核实前缀、在描述符前重放置、用附件配置而非访问掩码判定 Load。全部纳入设计第 5 节、规格和任务。两人复核通过，严格校验后开工。

## 实施和架构核查

分配器在创建原生对象时保留实际堆、分配基址、大小、执行槽及周期。AliasedMemoryAllocator::FindPredecessors 按区间保留前驱，GraphAliasPlan 核对前后生命周期，GraphAliasExecution 在绑定前验证实际放置，若无法安全复用则丢弃本次未绑定的放置，重排一次。未引入跨图区间缓存。复杂子资源重叠回退时整个图都禁用本次复用，代价是峰值增大。

图执行器将跨队列依赖加入 GPUExecutionBatch。既有 BatchCommandExecutionRanges 在局部等待前分界，按实际队列使用槽内 Fence。单队列 Buffer 同范围交接由 RenderStateBarriers 收集全局内存屏障，沿用 ExecuteBarriers，在 AquireResourceCommandSet 中先于常量初始化执行。涉及纹理的同队列交接分开提交。普通 Buffer 和纹理的拆分均在最终边界确定后决定。没有修改公开渲染接口，分配器不录制屏障、不提交、不管理访问状态。探针仅限测试构建。

## 本机执行

- 在 RelWithDebInfo、Tracy ON、CA_SHADER_LIFETIME_PROBES ON 的项目构建目录用 MSVC 执行 cmake --build out/build/x64-relWithDebugInfo --target GPUBackendTester D3D12RenderBackend -j 12。out/gm07/b0.log、b1.log、b2.log。首轮 b1 实测后，b2 增加独立深度 Load 反例、统计状态和隔离槽快照，并让检查器保留带控制台颜色前缀的失败结果行。
- python -B Tools/check_d3d12_graph_aliases.py --results out/gm07/b3。14 个场景和 4 个关闭统计的独立进程。每项原始输出在结果子目录的 test_output/TestGraphAlias.log、report.json 和 config.json。evidence/events.txt 按场景保留探针行，kind 0、1、2 分别是 Buffer、常量和纹理。先按实际执行列表排列，再核对其内部操作。evidence/summary.json 含成本、像素和故障结论。
- python -B out/gm07/run.py b3 TestBufferSplit TestGraphTransfers TestDeferredGraphTransfers TestDeferredGraphQueues TestGraphKernels TestOrdinaryGraphRetirement。每项 GPUBackendTester.exe --backend d3d12 --test 对应用例 --headless 1 --report report.json，沿用 GM-07A 的隔离执行和报告校验。日志在 out/gm07/b3-Test*。
- 内存工具首次用错 capture 子命令，参数解析退出 2，未运行测试。改用 python -B Tools/check_gpu_memory.py collect --backend d3d12 --suite resources --results out/gm07/b3-mem，TestGPUMemoryStatistics 和 TestExternalTextureTransfer 的报告与内存校验通过。修订后的全部 26 份报告和进程退出摘要见 evidence/reports.json。

## 观测和边界

A 的实际区间 [65536,327680)，B 和两份常量分别在前 3 个 64 KiB 区间。双向均先执行无关前缀，旧侧成功信号覆盖最后使用，消费侧在初始化之前等待。Direct 到 Compute 复用占 327680 B，4 次提交、2 次局部等待。相同图独立分配占 524288 B，3 次提交、1 次等待。反向 3 次提交、1 次等待。同队列 Buffer 为 1 次提交、0 次等待，纹理 2 次提交、0 次等待。单图分配字节不代表驻留显存或帧率。

RGBA8 与 D32 各有真实交集，Clear、Store、Load 后遮挡、通过、背景分别为红、绿、蓝。颜色和深度的首次 Load 与丢弃后 Load 均零提交。受控拒绝实际重叠后，生产重排路径生成 0 重叠。录制错误零提交。注入局部信号失败，2 次提交后停止，未等待失败值，前缀图尾掩码为 3。图尾注入时掩码为 2，槽状态 unknown，再提交被拒绝。错误分支无末态发布。

多前驱、部分覆盖、双读者、共享常量队列选择、独立堆、代际、溢出、同时存活及拆分边界由生产函数受控检查。故障用测试构建注入，未触发真实设备丢失。

## 交付复审修订

gm7b_delivery 核对初轮 25 份报告和 17 份事件后指出四项。先恢复关联任务未完成状态，保留 b2 的原始结果。首轮关闭探针的 b-build.log 已显示 BUILD SUCCESSFUL，bn 和 bn-mem 七项常规测试已通过。

1. 初版在执行器中计算重叠。按原规格把纯物理区间分段移到资源管理的 AliasedMemoryAllocator。执行器只使用前驱和区间事实决定同步。
2. 首轮仅实测重排成功。新增 allocation，首次真实 A、B 重叠时拒绝候选，丢弃未绑定放置后，在第二次分配入口注入 bad_alloc。要求原生覆盖区间匹配，唯一一次注入，Failed/Acquire、所有掩码与提交为零，无完成点、录制、提交或发布。
3. 原边界用例混入其他拒绝条件。分别从可拆分的空批次加入纹理分界、Direct 和 Compute 全局屏障，检查生产转换生成一条完整获取屏障且无释放端点。
4. D32 无模板使用 NO_ACCESS。D32S8 原实现模板两端零初始化等价于 DISCARD，首版一律 NO_ACCESS 也不符合附件配置。改为按公开的深度模板附件配置生成 Clear/Store、Load/Store 或 DontCare，受控检查实际格式、深度 0.375 和模板 17。两位原前审者对第二次分配和深度模板补充场景复核后固定，本轮 D32S8 仅核实生产描述，不宣称对模板像素做 GPU 读回。

最终探针构建 b3.log，b3-check.log 和 b3-mem.log 均返回 0。新增失败样本的实际 A→B 区间为 [65536,131072)，第二次分配入口注入后 status=5、error=7、submits=0。隔离边界与 DSV 描述检查随每个专项执行。留存证据切换到 b3，首轮不作为补充场景的验收结果。

gm7b_delivery 重新比对 26 份报告和 18 份探针记录，四项修订复核通过。同步更正审计网页的区间前驱归属。恢复 CA_SHADER_LIFETIME_PROBES=OFF，执行 build.bat --offline-fetch --with-tracy --no-configure --render-fixtures，out/gm07/b3-build.log 为 BUILD SUCCESSFUL，退出 0。存在既有编译警告。常规构建以 b3normal 重跑其余五项（TestBufferSplit 仅在测试构建可用），b3normal-mem 重跑 resources 两项，均通过。2026-12-22 23:24（UTC+8）完成验收。

## 整批收尾复审

对照 077d5948 至 488301b5，执行与验收复审核对 4、26 和 7 份报告，未见放宽标准。实现与回归复审提出下列三项。后续补丁保留初次归档证据，最终数据单列在 evidence/review。

- 原有 VirtualBlock 峰值跨周期延续，失败重排会放大后续申请。Reset 同时清零最大尺寸和对齐。cycle 在同一测试分配器连续实际提交两块、一块与空集合，观测 327680、65536、0 B，块数与绑定数均为 2、1、0。对齐重置另核对代码。未以此代替实际执行槽长期留存审计。
- 普通上传只覆盖子资源零。对照紧排源数据长度、源索引和目标偏移。3×2 RGBA8 的 24 B 完整上传、23 B 缺失、非零目标偏移和源剩余空间不足分别进入生产函数检查。D32S8 提供 48 B 仍不能据此加载未初始化模板面。合法 Clear 和 Store 后再 Load 通过。
- 空通道 DontCare 和 Store 本身合法，之后 Load 会拒绝，即使更早已有 Clear。b4 仍以颜色契约识别有绘制的情况，后续复核发现非空绘制也可能没有任何像素写入。网页也已注明受检像素和反向旧目标的 36 B 写入范围。修订检查器按旧对象 ID 核实 Direct 上传。
- 两名原前审者分别复核追加场景和判据。保留原分配入口注入，另在第二次虚拟放置完成、物理提交前注入 bad_alloc，commitFailure 记录 virtualComplete=1，Failed/Acquire，零提交及零发布。注入不代表实际耗尽显存。
- 重新执行前述同配置、同工具命令，输出前缀从 b3 改为 b4，探针构建 b4.log，20 组进程在 out/gm07/b4，六项回归在 b4-Test*，两项内存回归在 b4-mem。28 份报告内外均为 0。原 18 组均重跑，新增 cycle 与 commitFailure。常规构建 b4-build.log 成功，b4normal 的五项回归与两项内存回归通过。

## 复核追加的丢弃与加载边界

gm7b_delivery 指出零面积裁剪和三角形列表顶点不足的反例。gm7b_subject 和 gm7b_criteria 各自复核并同意采用两者，确认空裁剪和 Draw(1) 都能通过 b4 的非空绘制判断。测试将两者与无绘制分别传给生产校验函数，检查单独丢弃合法、之后直接加载失败、更早的清除不能豁免、再次清除后加载成功。此项只检查录制参数和生产验证函数，不声称进行了这些反例的 GPU 读回。

图内临时附件缺少全覆盖承诺，取消按 Draw 数量推断有效内容。即使实际绘制覆盖全部像素，DontCare + Store 后未经重新初始化的 Load 也会被拒绝。外部附件契约保持原样。

按原有命令使用前缀 b5 重新执行。b5.log 测试构建成功，b5-check.log 和 b5-mem.log 均通过，20 个专项进程的 controls 均包含 discardDraw=1。六项图回归和两项内存回归通过。evidence/review/events.txt、reports.json 和 summary.json 保留 b5 结果，原 b4 结果仍在 out/gm07。

2026-12-22 23:44（UTC+8），主 agent 核对 b5-off.log 与 CMakeCache，CA_SHADER_LIFETIME_PROBES 已关闭。按归档时同一条 build.bat 命令执行，b5-build.log 显示 BUILD SUCCESSFUL，退出 0。b5normal 五项普通图回归、b5normal-mem 两项资源回归的进程退出和报告均通过，见 evidence/review/normal.json。

gm7b_delivery、gm7_final_regression 和 gm7_final_acceptance 对收尾补丁分别复核，原阻断已解除。复核覆盖了 b5 的 28 项测试，669 条事件与原始记录一致，19 条拆分记录与 GM-07A 最终结果一致。常规构建与七项回归由主 agent 单独核实。未发现放宽验收或新增阻断。openspec validate --all --strict --no-interactive 共 178 项通过。
