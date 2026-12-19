# S9 录制快照

北京时间 2026-12-19 20:23 起，目标 22:45。基线 a087904。本机 Vulkan、D3D12、已有 SDK、离线依赖和 CA_SHADER_LIFETIME_PROBES。无需其他设备或登录。

## 前审修订 r1

- 前审 A 和 B 都指出换代后用旧块新录与换代前录完是不同场景。保留 S8.5 旧块新录无授权时拒绝、显式指定旧版成功。所属图由 CRenderBackend.CreateRecordingGraph 取得录制上下文，完整 Pass 入图时固定程序。无归属入口可从仍为当前的参数推定版本，否则首次关联后端固定。旧块本身不能授权旧程序。保留结构录制的任意核名和空 Pass，提交前才做最终校验。
- 保留 TestGraphRecording 的原始公开来源指针身份、维度、核名及 TestGraphKernels 缺分配和错误步长断言。执行和依赖收集只读冻结副本。字典分派和四类 SetParam 在成功时冻结。直接填表在追加到父级时冻结，父级再追加时传递同一副本，复用源记录的独立追加可以捕获新值。显式重绑影响之后的追加。按图解析本地资源，不能把上次图的分配缓存给另一图。
- 实际在两端使用同一来源，红 A、蓝 B 后再改第三值，图形与计算各用可辨别数值和不同资源贡献结果。改变子字段、切换纹理或缓冲并释放调用侧引用。清屏及默认值与期望分离，读回能区分换错资源、换错值、两者都错。覆盖父子覆盖优先级、同名最后写入、直接填表、字典、重复追加及同图重放。检查两份真实访问，至少独立去除一份必要分配或验证真实生产消费依赖。
- 沿用同进程两端和同路径不同程序夹具。换代前录旧图，换代后执行旧、新、旧，含无参、继承、批次覆盖、先参数后程序、无归属首次关联、混代拒绝和同名旁端。检查提交结果和独立输出。原有门控验证真实 Pending、无提前开门及完成回收，增补快照弱引用、未提交丢弃。
- 前审 B 指出现有 RelWithDebInfo 的故障注入未开启。使用相同仅测试编译开关，使双端真实提交在有参数的前缀后、独立后缀前可控失败，检查 Partial、实际信号和未提交部分释放。已入队部分保活至对应完成点，信号不明的提交须隔离直到安全清理。各端隔离到独立进程。另跑 TestGraphSubmissionFixture 区分协议模拟与真实队列，不以模拟代替快照寿命或 GPU 读回。检查无新增全局等待。
- 托管由 Tools/check_generated_graph.py 加载本轮 GraphBuilders，沿用原有三个图和逐字节图像对照，新增同源红 A、蓝 B 的延迟编码读回、字典调用、来源释放后旧记录可用和新录拒绝。检查失败后重试、无残留引用、真实资源失效定位、借用失效及跨图导出限制，区分托管引用和实际 GPU 所有权。覆盖 NativeRenderSugar.SetPassParam 旧桥。记录同环境有无参数的构造分配、打包分配和载荷字节，不设推测的性能阈值。测试仅取本次日志。
- build.bat 完整构建，原生两端和托管双端报告、日志保存在 out/s9。继续保留双端旧库挂载、S7、S8、S8.5 回归。

B 核实旧桥实际入口为 ScriptRenderGraph.SetPassParam 和 Materialize。保留单次提交，连同 preflight 需要的托管资源元数据一起捕获。字典第二项无效时比较原编码并检查失效引用未残留。保留借用 ImageHandle 导出拒绝，不能把原先拒绝的行为改为允许。自动视口用 Tools/check_viewport_lifecycle.py 的 automatic-offscreen。

直接表的删键、替换、同指针 SetParam 重新冻结分开检查。普通字典写回相同指针无可观察变更，已有 SetParam 的值保持冻结。无参使用纯光栅模块，每次要求有实际提交并避免目标残留。混代只判断实际使用的参数，覆盖掉的父参数不参与。成对回退绑定及指纹、图录制、校验、执行与回收，保留 S8.5。

r1 两名审查者均放行，openspec validate --strict 通过。寿命直接观察冻结副本弱引用，区分来源对象和队列所有权。

## 实现检查点

原生公开表保留原指针。RecordedParameters 持有只读表，SetParam 先准备新表再发布，直接入口在复制子记录时补齐。子块独立快照，读游标所需的嵌套存储预先物化。程序按每次实际绘制或分派选择，录制上下文弱引用所属挂载表，提交阶段只校验被冻结的代际。后端在命令入队后只保留实际队列承接的批次，失败尾部不跟随已提交的快照。旧桥单次 Materialize，原有的重复执行能力保留。

build-r1.log 初次生成因审计表尚未登记新方法及 Comp 的链式返回证明中止。补表并明确转发返回 this。methods-r1.log 发现早于 RenderPass 类体的友元声明导致 CodeGen 误判缺 CA_CODEGEN_FRIEND。先按 Clang 定义范围读类体，保留旧回退。methods-r2.log 的 build.py --update-methods 成功，仅新增 CRenderBackend.CreateRecordingGraph 和 ShaderStruct.Snapshot 两个槽位。

build-r2.log 完整构建通过，命令 build.bat --with-tracy --offline-fetch --no-configure --render-fixtures。audit.log 对账 18 接口 167 方法，record-r2.log 对账 51 条命令和破坏样本。GPUBackendTester.exe --test 名称 --backend vulkan 或 d3d12 --headless 10 --report 独立文件，启用与 S8.5 相同的测试编译开关。results-r1.json 两端 12 个报告通过，覆盖 TestGraphRecording、TestGraphKernels、TestShaderVersions、TestShaderPartial、TestGraphSubmissionFixture、TestOrdinaryGraphRetirement。两端同进程换代前后图像和计算读回 R/B 两路值、G=37/103 判别资源，A=255/51 判别程序代际，重复前重置输出。无参图黄、青、黄。故障注入独立进程，真实 direct 信号 1，compute 0，Pending 时冻结副本前缀存在、后缀已过期，开门和完成后显式清理后端，前缀也过期。

Tools/check_generated_graph.py --build out/build/x64-relWithDebugInfo --results out/s9/generated-r1 两端由真实托管入口编排，来源在延迟编码前释放，Setter 与字典重放两次各读回红 A、蓝 B。各 64 条、5 轮托管分配对照，Setter 无参到带参构造 56832→127488 字节、编码 8704→10752、载荷 7168→9024，字典构造 63488→101888、编码 9728→11264、载荷 7872→9472。该差值包含资源凭据及快照句柄，未计原生内存，不外推为帧耗时。

results-r2.json 32 个报告通过，含 TestCSharpConstantColor 的独立旧桥图像、TestCSharpStructuredBuffer 和 TestCSharpTextureSampling 的新旧绑定与失效判据。core-r1.log 通过，Tools/check_viewport_lifecycle.py --build out/build/x64-relWithDebugInfo --case automatic-offscreen --results out/s9/viewport-r1 双端通过。

## 交付复审修订 r2

首轮独立复审提出旧托管镜像填表的凭据、无关字段干扰无归属选代、异端显式版本越过上下文、失败尾部旧版及同步回退整图保留四类反例。追加同一批验收。无归属无参图加未使用块，换代前追加，换代后首次关联读 B；所属图显式指定异端程序拒绝。真实故障用第二个库作为尾部，入队前缀后失败，释放图及调用侧旧版并单独换掉尾部库，验证尾部版本和冻结块弱引用均过期；同步回退若等队列完成后才返回，按其既有契约验证保活和安全回收，不要求返回 Pending。托管直填镜像的 ComputeBatch 和 RenderPass 使用显式释放的实际资源时，在追加前带作用域定位拒绝且可重试；遮蔽的父绑定不误判。补跑本机 automatic-window 的 parameter-rejected，保留原来 automatic-offscreen。

r2 的独立前审均放行。使用仅更换版本的异端误配、真实需要参数的镜像光栅和计算模块、未提交 Tail 独立库的代际弱引用。同步反例使用 Vulkan 的 ExecuteGraphTracked，保持启用完成点并在实际入队后、同步等待前注入故障，便于精确验证在途状态。Vulkan 所有模式均保留外部资源所有者，结束录制后释放 CPU 绑定查找表；提交所有者按 Pass 记录被实际队列接收的版本及参数。旧桥先给出字段级诊断，失效缓冲覆盖落图后，失效图像覆盖落图前，两个场景都断言不执行。首次重建 build-r3.log 在 UsesBlock 对字符串视图的类型检查处失败，改为透明查找后重建。

build-r4.log 构建成功。results-r3.json（双端）、results-r4.json（Vulkan CASCADED_SNAPSHOT_SYNC=1）、results-r5.json（双端回归）及 viewport-r2 的两端自动离屏和窗口通过。三种实际队列模式均在 pending 时观测到 tailVersionExpired=true，direct=1 compute=0。两端窗口日志明确记录 viewport-rejected parameter 的 Export。新增字段镜像用例在 generated-r2 中失败，直接填表的空 ShaderInfo 有有效路径哈希，但应继承父程序。修正 isValid 的空路径判定，保留原始失败记录和原输入重试。

最终 build-r5.log 成功。results-r6.json 共 44 份报告，results-r7.json 同步故障 1 份，generated-r3 含镜像四种入口失效定位及重试日志和原图像 3 份逐字节对照，viewport-r3 含双端自动离屏及窗口和 Export，core-r3.log、record-r5.log 均通过。镜像拒绝测试只断言追加阶段和记录数量，双端执行读回由另两类生成录制及旧桥场景证明。故障前缀完成后的释放核验在安全清理后，未宣称隔离时自动回收。原生交付复审复核修复和最终原始报告后同意归档。

托管交付复审逐一核对最终 r6/r7、generated-r3、viewport-r3、record-r5 和 core-r3，确认镜像凭据和窗口导出两处缺口均关闭，同意归档。
