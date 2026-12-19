# S8.5 执行记录

基线 ca5258d。北京时间 2026-12-19 19:29 开始，目标 22:30。当前 PC。复用 S7 双实例 GPUBackendTester 和 S8 的图、读回、原始反射及库清单验证。保持 ShaderInfo 线格式和已有绑定编号，版本选择在所属图与后端之间传递。库锁保护发布和取引用，GPU 缓存的保活与回收遵守图完成点，公共版本不暴露后端对象。录制快照留到 S9。

## 双人前审后的验收设计 r1

- 两份前审指出，分进程、只比摘要和只比清屏色会漏检。用同进程 Vulkan 和 D3D12 各自创建图、RT、计算输出、读取，独立挂载同名库和旁库。单侧切换后验证另一端和旁库不变。两组独立完整库，图形及计算模块 A/B 路径、类型和目标布局相同，输出分别红/绿和蓝/黄，使用新目标、不同清屏、非空提交与逐通道读回，预热 A 后 B、显式保留 A 的新调用、再 B。片元控制颜色时只证明图形程序选择，不声称单独鉴别顶点变化。
- 拒绝重复普通挂载、未挂载名替换、过期及旁库/异端预期、错误目标、损坏内容、清单摘要不符、独立重签的布局矛盾。沿用 ShaderLibraryTests 的内在冲突构造，避免先命中摘要。每项查原因、当前身份和摘要、两种输出及旁库/异端未变。另验同预期双写一胜一败、A→B→A 旧 A 不复用。并发读按单个版本核对，不把独立两次查询跨越发布判错。
- 在 A 时保留非空的旧 FindTargetLayout、FindShaderStructData 和 FindShaderRootStructData 结果，释放 A 的引用、图和块后仍能安全访问。误配旧块与新版本在提交前拒绝。用 A 独有元数据或保留独立旧字段证实来源，合法新版布局差异本身不是拒绝理由。
- 前审和 dumpbin 确认默认 RelWithDebInfo 无 TestGraphQueueGate，构建时用显式 CMake 测试开关启用现有队列门控和只读缓存寿命探针。单独一轮先预热真实管线。在队列门控下延迟提交，替换后释放调用侧版本及图，开门前检查完成点 Pending 和对应实际 GPU 管线仍存活，开门并按真实完成点等待，驱动正常退休后旧代可回收。门控配超时释放，提前开门不计通过。不把空标记、裸元数据或总体显存单独当作 GPU 生灭证据。替换和回收不增加全局空闲等待。若等价底层资源共享，核对独立代缓存持有者退出。
- 两种启动顺序、既有 TestShaderObjects、TestShaderLibraryMounts 和 TestNestedShaderBindings 做回归。使用 build.bat，保留本轮原始日志 out/s85。

两名独立审查员均复核并放行 r1。两端各作一次被替换方，未挂载名检查失败后仍不存在。编译时只启用本地专用探针，公共接口不承载测试钩子。

## 实测记录

配置沿用已有本机依赖与 x64-relWithDebugInfo，CMake 显式指定 CA_SHADER_LIFETIME_PROBES=ON（默认 OFF），配置日志 configure-r1.log。首轮语法检查发现 ShaderLibraryArtifact 未直接包含 ShaderStructData 的定义，补上 Compiler.h 后通过。build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 见 build-r1.log，最终测试入口重建见 ninja-r1.log，dumpbin /exports 核实两个后端都有 TestGraphQueueGate 与 TestShaderPipelineMask。

GPUBackendTester.exe --backend vulkan 或 d3d12 --test TestShaderVersions --headless 10 --report 独立文件。results-r1.json 两种加载顺序通过，两端各作一次被替换方。详细日志含单侧切换、各错误的独立原因、旁库读回、过期 A 引用、并发读和唯一胜者、两个管线处于 Pending 时的 mask=3、实际完成后 mask=0、弱引用过期和原始元数据可读。门控未超时。没有使用显存曲线或用空引用替代 GPU 证据。

results-r2.json 中 17 个既有用例两端 34 份报告通过，覆盖旧挂载、嵌套绑定、队列、纹理、图及脚本导入，并使用 out/s8/rebuilt-r1 的历史库夹具。CoreTests 的 core-r1.log、Tools/check_generated_graph.py 的 generated-r1 均通过。

对最终源文件再次执行完整 build.bat，build-r2.log 记录 BUILD SUCCESSFUL。results-r3.json 重新验证两种顺序通过。

## 交付复审补充 r2

复审定位到正式读取只核对入口名和布局阶段，缺失程序可以通过重算整库摘要进到运行时。按前审 A 的建议，从有效 B 的第一条实际入口解出摘要，追到程序表，先用阶段、字节数和重新计算的内部摘要确认定位。每份独立改一个字节，分别改成不存在的引用、程序记录阶段不符、载荷字节不符。长度及其余元数据不变，重算同端整库清单，核对读回文件和清单。错误分别命中缺失程序、阶段冲突、程序内容不符，错误文字用于区分失败层。每次沿用当前 A 及 invalidFile 和 checkA 的双端双库身份、摘要及图形计算实际读回，之后同源有效 B 成功替换。原场景完整保留。

A、B 均放行补测。B 指出的完整 32 字节新引用全库搜索放在改写前，程序阶段改为另一个有效枚举值。

正式读取在两端的 Bytecode() 只读视图上校验内容，核查每个入口的引用和阶段。保留 v1、v2、v3 格式。build-r3.log 构建成功，results-r4.json 两种启动顺序通过，日志 Program0/1/2 分别命中指定内部原因，随后 checkA 成功，最后合法 B 仍可发布。results-r5.json 34 项既有回归、generated-r2 和 core-r2.log 均通过。随后给引用和阶段错误补上具体入口名，继续定向重测。

build-r4.log 完整构建成功。results-r6.json 的双端版本与挂载共四项通过，TestShaderVersions-*-r6.detail.log 均标出实际受损的 main 入口。

交付复审已对修复后的代码、build-r3/r4、results-r4/r5/r6、生成图和 CoreTests 再次逐项核对，原阻断关闭，同意归档。
