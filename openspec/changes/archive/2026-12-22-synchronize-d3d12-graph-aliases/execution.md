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
