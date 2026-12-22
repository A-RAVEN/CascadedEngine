# GM-07A 执行记录

基线 677369fb 已推送。2026-12-22 22:41 开始，目标 23:45（UTC+8）。下一项 GM-07B 目标为次日 03:45。只提交本轮 GPU 工作，保留并行的 3D 规划。

## 前审与修订

- 题面审查 gm7a_subject 独立指出逻辑批与真实批、提交范围、图首屏障可能混淆，透明度相同会掩盖中间绘制缺失。核对执行器保留物理批 0、采样着色器只使用 alpha，采纳透明 Y 与不透明对照、中心和背景判据。
- 判据审查 gm7a_criteria 指出用途兼容可能跨队列，且按录制回调观察会误判 Release 先于主体。核对收集顺序和最终提交范围，采纳单队列同提交限制、独立终点字段及生产规划函数对照。跨图回归不代替图内判定。
- 两人均已复核通过 design 的前审固定场景、delta 及 tasks 2.2 和 3.1，严格校验通过后实施。错误副本仅离线检查，不提交。

## 实施检查点

执行器将同队列的隔批转换暂存至外部传输和队列依赖确定，按批次信号、等待和范围决定一次完整屏障或成对入列。测试构建用独占外部 T 的原生身份筛选最终命令列表，分别观察复制、顶点绑定和屏障。

## 实测

- 本机 RelWithDebInfo、CA_WITH_TRACY=ON，使用项目 MSVC 环境配置 out/build/x64-relWithDebugInfo 的 CA_SHADER_LIFETIME_PROBES=ON，cmake --build out/build/x64-relWithDebugInfo --target GPUBackendTester D3D12RenderBackend -j 12。日志 out/gm07/a-config.log、a1.log、a2.log。
- python -B out/gm07/run.py a2 TestBufferSplit TestGraphTransfers TestDeferredGraphTransfers TestDeferredGraphQueues。每项单独使用 Tools/run_gpu_regression.py 的 execute 及 check_report，GPUBackendTester.exe --backend d3d12 --test 对应用例 --headless 1 --report report.json，环境 CASCADED_EDITOR=0、CASCADED_TEST_OFFSCREEN=1、CASCADED_GPU_MEMORY_STATS=1。原始进程命令、退出、日志、报告在 out/gm07/a2-Test*。四项进程和内部报告均为 0，摘要见 evidence/reports.json。
- evidence/split.txt 为 a2-TestBufferSplit/test_output/TestBufferSplit.log 中的 19 条原始探针行。kind 0 是传入 Barrier 的最终值，1 是 CopyBufferRegion，2 是顶点绑定。T 在序号 2 上传，4 开始，7 结束，8 使用。X 在 6 使用。两端访问均为 1024→1，整 Buffer，生产 512、消费 8，SPLIT 为 2147483648。相邻组只有序号 2 的一次完整转换。两组均一次 Direct、无局部信号或等待，中心 127,127,255,255 且角落绿色。四项损坏副本均被拒绝。跨提交和队列排除由生产判定函数检查，未用跨图结果代替图内证明。
- 代码复核从 PrepareBatchResourceBarriers 经 ResolveBufferSplits 到 GPUExecutionBatch 的 AddBufferBarrier、ReleaseResourceCommandSet 和 AquireResourceCommandSet、RenderStateBarriers::ExecuteBarriers、BatchCommandExecutionRanges。无新增原生屏障调用、提交、等待、GPUGraph 公开接口或分配器修改。仅在探针构建额外导出三个测试入口。测试侧 WaitIdle 在观测窗口结束后仅作读回准备。

交付复审发现首版提取脚本从外层 stdout 读取导致摘要为空，已改取用例自身日志并核对 19 行。原始日志和报告未改动。

- 关闭探针后 build.bat --offline-fetch --with-tracy --no-configure --render-fixtures 返回 0，out/gm07/a-build.log 显示 BUILD SUCCESSFUL，存在既有警告。
- 复审确认首轮错资源副本用空指针只模拟缺失，无法证明另一个有效资源。已改为从提交记录中提取批 2 顶点 X，要求非空且不同于 T，实际把终点改指 X 再检查。此修订恢复原定负样本语义，首轮资源项不用于放行。

修订后 a2 四项均重新构建并执行。有效 X 替换 T 的副本被拒绝，其他负例和真实图均符合预期。以 a2 作为最终证据。

## 交付复核

gm7a_delivery 对照基线、工件、生产与探针调用链、两轮原始数据，确认上述两个问题均已修正，复核通过。未改生产接口，无分配器越权或旁路提交。真实离屏专项为 Direct 单队列，跨队列与共享队列的排除限于生产判定和代码复核。最终探针版再次运行同一 build.bat 命令，a2-build.log 为 BUILD SUCCESSFUL，退出 0。22:58 完成验收。
