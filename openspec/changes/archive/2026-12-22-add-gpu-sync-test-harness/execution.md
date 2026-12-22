# GS-01 执行记录

基线 abca6f7d 已推送。本批 2026-12-23 00:18（UTC+8）开始。GS-01、02、03、04 目标分别为 02:00、04:00、06:30、08:00，留至 08:45 整批复审。仅提交 GPU 改动，保留并行 3D 工作。

## 前审

gs1subject 从原始夹具核出门控与普通路径、损坏副本和进程隔离差异。gs1criteria 查明现有导出、跨图时间线与槽内 Fence 的区别。采纳两者的固定用例、证据、清理与误判修订，见设计末节。单开 RelWithDebInfo 探针没有普通结果导出，实施时同步扩展原有测试护栏，保留普通版本行为。

两位前审者均复核通过后实施。RelWithDebInfo 测试构建使用 CA_SHADER_LIFETIME_PROBES=ON。常规构建关闭该选项。原 Debug 专用 TestGraphReadBeforeOverwrite 的 3/7 验证未计入。仅使用当前 PC 的两个后端，一进程一个设备实例，图执行串行进入。未修改公共头、已有回调或生产同步决策。

## 首次运行及修订

- 以 python -B 调用 build.run_msvc，在 out/build/x64-relWithDebugInfo 执行 cmake -S . -B out/build/x64-relWithDebugInfo -DCA_SHADER_LIFETIME_PROBES=ON 和 cmake --build out/build/x64-relWithDebugInfo --target GPUBackendTester D3D12RenderBackend -j 6。out/gs/first 的两端退休测试均以预热未提交退出 1。构造 Pass 时尚未绑定纹理，原有预热被拒绝却未检查。将 Pass 快照移到绑定之后，保持预热成功断言，second 双端通过。
- s1d 的检查器揭示 D3D12 退休观测漏报。录制结束即释放图引用，改在槽收集仍有引用的资源时记录。Vulkan 补齐排空回收。s1e 全套测试及 s1normal 常规回归通过。两端有限门控都按正常释放、提前返回和看门狗三种原因核对，原有 12 轮快照及故障后内容保持未删。
- gs1delivery 初审指出信号代际与 Vulkan 作用域误判。修订 D3D12 信号及等待使用设备图代际，按时间线身份与真实提交核对发布。Vulkan 释放须覆盖前一访问阶段，等待作用域须对应实际覆盖释放的信号。离线模式核对构建开关、用例与采集参数，实际同步回退与独立队列分列。用槽满调用的进入划定 Pending 观察终点，避免将工作线程在 Signal 返回后才写出的事件当作解锁瞬间。
- 内部资源以执行代际、槽周期与实际绑定区别。四图共享外部 Buffer 由夹具全程持有，使用当前实例与对象身份关联。没有以地址相等推论跨生命周期同一对象，未声称已实测设备重建或两个地址同时重用。受控身份代际复用归 GS-02。

## 最终测试与复现

- out/gs/s1f.log 为测试构建。python -B Tools/check_gpu_sync.py --results out/gs/s1f，重查加 --offline。两端各有两条实际队列，TestDeferredGraphQueues 中 D3D12 共 31 个已执行列表、Vulkan 18 个命令缓冲，前四图分别写、读、写、读。两端各自开关采集的四图提交数都是 1、2、2、2，读回和作用域断言通过。按列表实参核对丢失等待、信号代际、必要屏障与截断，Vulkan 另核对源及等待阶段，D3D12 另核对拆分端点及有效传递。受控错误只作用在记录副本。
- 两端的普通退休分别确认 4、2 个槽 Pending，压力释放、提前退出、看门狗三种解锁都核对了门对象、回调清理、完成点和释放后的槽回收。D3D12 复核 GM-07A、GM-07B forward，实测三个物理交集。共八个原生进程。运行器另核对坏报告、退出 17、1 秒受控子进程超时。各运行根的 build.json 记录配置、基线和模块散列，命令见各例相邻 JSON。用例报告、轨迹及测试日志按原目录结构保存在同名证据包，可解压到空目录后以该目录运行 --offline。原始完整输出保留在 out/gs。

- gs1delivery 复核 s1f 变更、原始记录和 46 个证据文件后确认原阻断解除。主 agent 将 CA_SHADER_LIFETIME_PROBES 恢复 OFF，执行 build.bat --offline-fetch --with-tracy --no-configure --render-fixtures，out/gs/s1f-build.log 显示 BUILD SUCCESSFUL，退出 0，有既有警告。python -B Tools/check_gpu_sync.py --normal --results out/gs/s1fn 两端共四项常规回归通过，无新增 trace。dumpbin /exports 对照 s1f-exports.log 和 s1fn-exports.log，双端保留提交与依赖探针，普通版无门控或普通结果导出，D3D12 无拆分测试导出。未在单队列、同步回退或设备重建上实测。

## 整批复审补验

归档后在 a6d490e5 上复审。gs_batch_regress 指出队列编号正确而实际等待发往别处的反例。gs_batch_subject、gs_batch_accept 复核时确认，等待在消费队列上发出，不能将其原生队列与生产者的地址比较。补验和复核沿用原始范围，仅在记录副本中扰动队列或族。

读取记录及构造派生时间线时，D3D12 的成功 wait、signal 和命令列表都要符合逻辑队列与非零原生队列的一一映射。Vulkan 按提交关联等待和信号，核对每张列表与提交的实际队列、族和成功标记，允许同族不同队列。未执行的提交和无列表的同步操作不增加命令执行覆盖。双端沿用原四图交接，D3D12 逐条改错成功等待或发信的队列。Vulkan 选首张成功列表及其所属提交，分别改错队列和族。副本均按预期原因拒绝，正常记录仍全量核对。
