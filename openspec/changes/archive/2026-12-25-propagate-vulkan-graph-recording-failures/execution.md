# RA-03 执行记录

基线 71422eb9，北京时间 12 月 26 日 01:06 开始，目标 04:15。ra03_subject 先独立审题，ra03_criteria 审查判据。两者均发现前缀歧义，且仅观察返回值无法证明未发布。按 CompileAndExecute → Execute → RecordBatchCommands → RecordRenderPass → SubmitBatches → ApplyExternalResourceStates 实际顺序核对。BuildPipelineStates 曾可跳过失败 RenderPass，原同步缓存创建返回空而录制返回，延迟分支直接创建设备对象。外层 Fail 保留第一错误，DeviceLost 优先。采纳两份意见修订至设计 v2。

## 面向测试用例编程专项审查 · 设计

Hardcoding 与 Test Overfitting 分别核对无名称或尺寸分支、变换创建次序与提交模式仍适用。Teaching to the Test 核对注入仅在设备边界，原录制和队列路径实际执行。Benchmark Gaming 不以未提交时间计算性能。Specification Gaming 核对缓存命中不能算创建失败、录制前缀不能冒充已提交、保留清屏与纯传输。Reward Hacking 核对错报失败、漏记提交、缺状态证据与旧像素不能通过。GPUBackendTester 不写后端状态，接口和隔离仍归原所有者。B01 开放，待 v2 复审。

两人 v2 复核均通过，严格校验通过。失败图独占对象作为释放见证，分图核对注入与恢复，独立检查 Partial 日志里的 allocationRetained，按上述版本固定材料。

### 修复前复现边界

基线保持同步 catch 返回空与录制静默返回。新增探针只按显式启用的创建次序抛出 vk::OutOfDeviceMemoryError，普通执行不读参数。不识别图名、资源或测试尺寸，不模拟返回值、不代替真实提交。以新入口实际报错和完整创建、录制、发布轨迹为证，单纯非零退出不能证明 B01。原始命令及退出码随证据归档。

red-build 成功。red/sync-1/sync.trace 的 g=3 有三条 copy、首个 fb_inject、第二目标 draw，submit 成功、apply_states、四次 publish，返回 Success/None，掩码 1/1/1。子进程和外层均退出 1，日志明确记录了注入异常与错误结果。B01 从可达升级为本机复现。

## 面向测试用例编程专项审查 · 实现（验收前）

- Hardcoding。后端未引入名称、宽高、次数或 shader 准入条件。记录当前执行真正创建的同步缓存键，失败且未提交时由原所有者撤回。尺寸、像素值、两次次序只属于 tester 与证据校验。
- Test Overfitting。核对 BuildPipelineStates、RecordRenderPass 和 Execute 到统一提交前边界。RenderPass、附件视图、Framebuffer、必要流水线缺失均不能漏画成功。不同目标、不同顺序、首个和后续失败共用路径。无附件无绘制、无绘制清屏和纯传输保留原语义。
- Teaching to the Test。故障入口只替代设备调用的失败结果，使用真实图、缓冲上传、录制、清屏、三角形、读回及恢复。普通构建移除入口和 GS 事件；未改生成器或公共接口。执行器保留最初 Recording 并重抛，DeviceLost 仍可升级。只有提交成功才可发布末态。
- Benchmark Gaming。未减少正常工作量或新增 WaitIdle。同步缓存 miss 多记录键，命中不重复创建，直接失败时释放未提交资源；不宣称性能收益。
- Specification Gaming。失败图禁止提交、呈现及发布，独立验证真正的部分提交、前缀点和隔离。失效图像和缓冲全量比对，恢复检查变更、实绘、清屏和原实例。新增缓存回滚、实际创建与命中分开计数。
- Reward Hacking。原始子进程、配置、GS 与日志一并保留。检查器核对真实模式、图范围、录制次序和失败原因，缺命中、伪提交、伪发布、丢失恢复绘制应被拒绝。普通回归不替代故障用例。实现走查未发现六类特殊分支，B01 仍待验收和独立复审。

### v2.1 中断、修订与复核

green 六案通过后，reg/TestEmptyGPUGraph 在传输图成功后触发 window-show，外层终止进程，结果不计通过。发现旧测试默认创建可见窗口。两名原审查者均通过修订，核对 GLFW_VISIBLE、GLFW_FOCUSED 在创建前传入，实际 Win32 surface 与交换链路径不变。已复查实现差异仅两个 NewWindow 参数，保留全部提交、呈现、完成断言及外层保护，包括 D3D12 仍需 S_OK。不隐藏弹窗、不以替身或删减工作冒充通过，六类专项复核通过。保留首次中断目录，另起新目录重跑。RelWithDebInfo 定义 NDEBUG，第二窗及多窗循环仅走读，未作为本次实测结论。

### 修复与验收读数

同步与延迟共用后端设备创建入口和调用方错误处理。使用 Vulkan 唯一句柄守住缓存和本地向量接管前的异常窗口。同步图仅追踪实际新增的缓存键，在 FinishRecording 中有错且无提交时撤销。延迟图沿 Release 销毁帧缓冲。执行器在异常上保留具体 pass、阶段、异常原因，提交前和状态发布前都检查失败。Acquire 成功后与真实提交后的隔离仍归原执行器。未改接口、上传器、队列顺序或等待策略。

- 最终探针构建 hidden-build，回归 reg2。TestEmptyGPUGraph 在 Vulkan 和 D3D12 均取得 presents=1/1，捕获完成。另有 Vulkan TestImageUploadFailure、TestDeferredGraphTransfers、TestDeferredGraphQueues。五进程全部成功。
- final-probe 四个创建错误在实际设备调用边界命中。同步按 64×48、96×64，延迟反过来。g=3 均有三条真实缓冲复制录制，第二次失败前均有一次 draw。Failed/Recording、三掩码和提交数均 0，完成点为空，无状态应用、发布或呈现。同步第二次故障撤回一项新缓存。独占弱引用释放，两张图与缓冲哨兵全等，原实例恢复图两张均通过实绘和清屏，之后清屏无 draw，同步两次缓存命中。离线 replay 以 Python -O 复算，包含删除注入、插入提交、状态应用、发布或删除恢复绘制的负对照。
- sync-partial 与 deferred-partial 真实 Direct 提交并取得值 1，Compute 无点。队列闸门期间 pending=true，快照前缀存活、尾部释放、allocationRetained=true。完成后再次提交被拒绝，安全关停后前缀及分配均释放。未发布整图状态。两案由 TestShaderPartial 的提交后故障触发；没有模拟实际驱动丢失。真实 WSI 成功回归和离屏图创建失败恢复是两组证据，不将其合并推断为获取交换链后失败可重用。

normal-build 关闭探针并执行 build.bat，BUILD SUCCESSFUL。普通配置 normal 同一组五个回归全部通过。证据 evidence.zip 包含原始构建日志和退出、各级运行命令和结果、原始轨迹、报告、首个反例及窗口拦截记录。red-check 离线核对修复前的错误成功。可将证据解压后用 Tools/check_vulkan_recording.py 指向 final-probe 加 --offline 复算。待交付复审。

### 交付复审

ra03_delivery 以 71422eb9 对照最终改动及 219 份存档原件，确认两类失败、缓存、完成证明、复跑和普通构建清单。未发现降标、六类红线或接口越界，支持归档。主审复核 red、final-probe、reg2、normal 及两次构建后关闭 B01。此前同步图成功不得证明必要录制均完成，改以本次故障传播及恢复回归为准。未保留探针二进制，仅保存清单和原始记录。
