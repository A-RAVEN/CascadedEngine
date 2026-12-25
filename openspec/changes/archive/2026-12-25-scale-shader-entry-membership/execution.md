# RA-06 执行记录

基线 cf6e0bf3，12 月 26 日北京时间 01:57 开始，目标 07:30。ra06_subject 盲审题意，ra06_criteria 判据前审，均指出旧版能力、实际绑定二次重建、同阶段误判和位置聚合缺口。核对 Compiler.cpp、ShaderBuild/Cache、ShaderLibraryArtifact、两端 ShaderImporter 与 ResourceBindingInstance 及 D3D12 PhysicalBufferPlan 后修订为 v2。保留原始规格与验收，版本边界单列增量。

## 面向测试用例编程专项审查 · 设计

Hardcoding 字宽仅用于字内分解，样本数值与名称不进入生产准入。Test Overfitting 覆盖双目标、同阶段异成员、数量变更、四类资源、数组和两类绑定。Teaching to the Test 区分真实 Slang、人工集合传递、历史库与实际绑定路径，禁止仅验辅助函数。Benchmark Gaming 对齐完整程序与输入，缓存命中和重编分列，不作性能承诺。Specification Gaming 精确空或全集与保守来源分开，不以丢弃历史能力换版本。Reward Hacking 保留固定基准、实际启用历史分支、逐入口核对及正确摘要的负例。未改渲染资源所有权。B04 保持开放，待版本和验收材料复核。

v2 两人均复核通过，严格校验通过。兼容投影在字宽处饱和，禁止越界位移。合法摘要的坏记录以位置、尾位、字数、来源、入口顺序等可判定条件拒绝。结构合法但错换成员交给独立列表比对。旧版先在 Probe.slang 核对仅 fragment 读取的资源，保留原有保守断言，额外核对能否区分实际成员。

## 实施与首个失败点

- 开发机本地独立构建 ShaderArtifactProbe。原编译器运行成功，red-members 依据 Probe.slang 的 objects 仅读于 frag，期望掩码 2，实得 3。高位旧实现的有符号移位只作静态反例。新实现小样本两端均精确为入口 1，仍覆盖两阶段同步。
- 编译器以原程序序号查询 Slang，按寄存器、空间和类别聚合。新增 CodeGen 类型，原后端字段名 usageMask 保留以兼容增量生成依赖，类型已替换。首次改名导致 gen2 的旧生成头找不到字段，恢复字段名后 gen3 成功，新增两端类型及偏移断言。ADL 定制只作用于库传输，缓存走普通生成器。程序校验前移至写缓存之前与报告命中之前。
- 开发探针 wireprobe 通过，layouts 独立重建 v3 和 v4，旧 15 模块和 Mesh 前缀不变。high 实编译两端 332 个程序。fixtures 的人工注入漏掉原生数组路径的 []，独立解码器发现期望低 32 满、实得六个稀疏入口。仅修正人工输入匹配，验收清单和判据不变，须重跑。此前记录均为开发排障，不计作最终放行。

## 面向测试用例编程专项审查 · 实现（验收前）

1. Hardcoding。沿 EntryMetadata、ShaderEntryUsage、生成头、ShaderBuild、LibraryWire、双端 ShaderImporter 和 ResourceBindingInstance 复核。生产分支依据目标、Slang 查询返回、实际程序数、用途及协议版本。32 只作 uint32 字宽和旧载荷上界。67、99、具体名称、人工关系及固定摘要只在测试。交换名称、数量和数组形状仍按实际目标处理。
2. Test Overfitting。分别检查普通绑定、常量缓冲和块内原生范围，缓存及直接编译共用目标校验，结构化数组末项按后端展开。精确空、低字满、高位独占、精确全选、保守来源都有判据。同阶段交换只看阶段 OR 会漏检，逐个核对程序、关系和非成员。
3. Teaching to the Test。真实 Slang 和人工注入分库，两个目录都经公开 Assemble、Publish、自检读回、真实 Mount 或 Replace。检查阶段取自装配的实际表，没有测试专用后端路径。旧版路径通过版本日志核实；实际绘制与调度另跑原用例，不将大程序库挂载说成高位入口绘制。
4. Benchmark Gaming。各入口保留非空程序和相同物理布局，逐库比较旧前缀。动态集合增加按字存储、查询、日志和新段，精确成员不减同步工作。保留命中、重编、无缓存全量及其产物比对，不推导提速。
5. Specification Gaming。两端 GetShaderStageUsage 读成员，GetSynchronizationStages 按原模块全覆盖，D3D12 图路径与物理计划同裁剪。库保留原 v2 及 v3 固定基准，对高入口旧库要求重建。既有布局、程序、摘要和清单反例均保留，额外校验新段、版本、顺序及重复数据。不允许仅按版本号或摘要拒绝来冒充结构校验。
6. Reward Hacking。保留初始失效、生成器和人工夹具错误；损坏库重新计算摘要，缓存旧版本改写后保持长度和有效摘要。验收保存原命令状态、报告、原始日志和修复前后差异。无变更统计或检查器阈值。编译器、公共渲染契约和后端私有实现各自拥有相应数据，测试不访问后端私有类型，无额外资源提交。

实现静态审查未发现依赖特定入口编号或测试工作负载的生产路径。进入验收，B04 与人工夹具的修正均待验证。

### 复审与修正

accept-gpu 的 Vulkan 挂载在 DuplicatePosition 旧反例失败，原判据要求重复或缺失路径的诊断，实际在新加入的范围计数时先发生 invalid vector subscript。保留原场景、原断言与失败日志。将已有声明与布局校验置于计算范围前，构建及缓存也先校验目标布局。缺失入口沿用原错误，位置互换单列；复查同路径错误均在正式准备前返回，不以异常类型宽泛匹配。托管 Gallery 另对比真实源目录和读取的路径，并将段长度损坏后验证拒绝。复审六项未改变适用输入、工作量、既有验收判据或证据，检查器仍以完整程序表为准；新增检查没有对应生产特例。等待重测。

fixed-gpu 双端挂载、嵌套绑定及 C# 导入器已过，TestShaderVersions 在制造布局冲突时误读 v4 最后的集合尾标。保留实际单字节截断反例和 Invalid serialized shader library 断言，读库报告该错误及缺少尾标。冲突夹具仅分离并原样保留集合段，继续使用原重复位置冲突与原诊断，不改变负例目的。managed 的 Gallery 两个版本均在两后端核对三条真实来源并拒绝无效长度。fixed-cache 旧版四项重编、再次命中。两人预审的场景、输入语义与验收门槛不变。

复查封装，双端各自实现 ValidateDescriptorCopies 并传入有序表，不在共享层按后端成员名称分支。删除同路径旧 ImguiContext 调试日志条件与旧注释中的专名断点，不改变绑定行为。专项复核未发现根据测试名、模式或样本选择的生产路径。添加可复跑的 --layout-fixtures 入口，检查器保持逐入口原判据。后续以双端实际挂载及开启队列探针的版本测试补验。

## 验收检查点

out/ra06 各同名 JSON 保留命令、退出状态及环境，日志和子目录保留原件。均为本地 RelWithDebInfo。ShaderArtifactProbe、ShaderBuildProbe 单独构建。final-art、final-publication、final-layout、matrices、compat、accept-core 成功。final-layout 各目标独立核对 15 模块、2 模块，旧 v2 程序字节、v3 完整前缀与 v4 分段重编码一致。C# 导入器另验固定新旧双摘要。managed 真实运行 GameInputTests --script-compiler，核对 Gallery 改动两端发布、来源及坏长度。fixed-cache 四个候选均以正确摘要的旧版记录触发版本不匹配，重编，下次启动命中并逐件对照无缓存。此处是版本字段负例，不把伪造旧版本字段称作历史缓存。

最终代码开启 CA_SHADER_LIFETIME_PROBES 的 probe-on-build、probe-versions、probe-entries、probe-graphics 成功。两种启动顺序的 TestShaderVersions 真实双端均识别旧版队列未完成、仍存活和完成后释放；两端的 TestShaderLibraryMounts 分别实际进入 v1/v2/v3/v4，两个模块运行 67、99 个入口的完整编译、装配与版本替换，真实及人工集合、七类坏库均由 check_shader_entries.py 判定。另过双端嵌套绑定、C# 导入、图像依赖、Shader 对象测试。普通配置最终构建与复跑进行中，尚未放行。

## 第一轮独立交付复审与阻断

ra06_delivery 从真实 probe-graphics-work 日志发现 S8Boundary 和 S8Samplers 层次关系错误，影响旧层次、v4 副本和构建缓存。主审核实两端原始输出及源码，确认 v2 的测试过拟合和规格风险，旧验收不成立。保留 normal 及探针各项绿态，不作为本问题通过证据。相关任务退回未完成。修订 design v3 与 tasks，ra06_subject、ra06_criteria 两人复审同意继续，严格校验通过。新增同一根目录相同输入的冷、热、禁用缓存三份对照，逐目标模块记录调用数，新进程热命中必须完全零编译。混合布局确认原生表为空，纯块分别检查层次与目标范围。均按完整路径区分同名字段。六类专项见 v3，只有解决反例并经独立复审后才可放行。

## 面向测试用例编程专项审查 · v3 修复实现（复验前）

- Hardcoding。新增 DescribeShaderEntryLocations 沿公共 ShaderBindingPlanBuilder 计算位置，生成树按父链组装完整字段路径及绑定种类，去除容器及数组边界时保留所有字段。隐式全局常量走 Slang 全局槽位。字节和类型缓冲仅增加位置描述，不扩展实际原生绑定范围。没有按模块、槽位、空间、深度特判的代码。
- Test Overfitting。S8Boundary、S8Samplers、Mixed 均为验收输入，最后一个混合样本顶点和片元各依赖不同层次的同名叶子及常量，访问末项；松散缓冲只由片元读取。冷、热、禁用缓存均核对完整程序表和层次、原生字段。高入口及人工集合保持。
- Teaching to the Test。测试从子链构造独立路径并与明确的按模块/路径/类别/阶段预期核对，挂载后用正式层次和扁平副本或原生重建输出再判。混合布局没有原生表，必须保留真实分支。无需绑定字典的公开位置计算和私有后端装配保持职责分离。
- Benchmark Gaming。实际输入与程序数量不变，缓存按各目标的 report 和实际编译数量核对，无缓存和热命中逐字节比较。没有承诺提速，位置表及路径映射有开销。
- Specification Gaming。旧层次和真实范围各自对照独立预期。拒绝用全保守、相同叶名、相同阶段 OR 或绘制成功替代。缓存键与载荷版本均更新为 3，版本 1、2 均须重编。旧版库能力及既有反例仍保留。
- Reward Hacking。保留首轮错误及重新构建。h3 首条缓存事件带 ANSI 清色前缀，原始日志有四项，解析仅读出三项，已仅移除终端颜色控制符，保持计数与关系检查，h4 两组冷、热、禁用对照均一致。等待完整 GPU 复验与交付复审，B04 仍开放。

## 修复后的核验

ra06_delivery 再次只读复核同一差异及日志，确认嵌套阻断已排除，六项禁令和封装复核无新缺陷。原 B04 的低位实证、移位上界、嵌套误报与缓存隔离均已处理。修订前探针显示画面正确，不能据此宣称层次正确。以下为修正后的独立证据。

- v3-layout 独立核对原 v2、重建 v3 和完整 v4。15 模块的两个端点 v4 长度分别为 Vulkan 262393、D3D12 348789 字节，原 v3 固定基准和初次 v4 摘要保持不变。新旧布局与来源的使用说明同步至设计手册。v3-art、v3-publish、v3-compat 和 v3-matrices 通过。
- v3-entry 对两个高入口模块和三份嵌套/混合模块分别在同一路径以禁用缓存、冷缓存、新进程热缓存编译。高入口每次实际编译共 332 个程序，三份补充模块每次共 12 个程序，热命中分别为 4、6 份目标结果，链接、布局和入口编译均为零。每组逐字节对照公开装配器发布的库及清单。v3-cache 另验旧载荷版本 1、2 均以正确摘要触发版本不匹配，重编全部四项，重启后再次零编译命中。
- v3-entry-work/mounts 双端实际版本读取核验。S8Boundary、S8Samplers 的原生范围分别为 9、4，原六项与内层同名两项均为片元独占。Mixed 无原生范围，外层常量和纹理、采样器只在顶点，内层三项和松散缓冲只在片元。逐模块、完整路径、资源类别和入口成员分离判定，同步仍覆盖两阶段。另核对人工精确空、精确全、低 32 位满、跨字稀疏和保守全。保留 7 类正确摘要的坏库，逐次拒绝、原代际查询及正常替换恢复。未将人工数据归因于编译器。
- v3-normal 两端各过 TestShaderVersions、TestNestedShaderBindings、TestShaderImageDependency、TestCSharpImporter 和 TestShaderObjects。v3-managed 通过 Gallery 两版实编译、热重载及来源。Mixed 与高入口验证编译、版本和装配关系，未用它们单独提交绘制，实际绘制/调度使用原图形回归。直接 HLSL 没有相同的链接目标布局，在 v3-art 中明确记录 conservative:all/2，精确成员结论只对应核对过的 SPIR-V 与 DXIL 目标。

最终复跑 checked-probe-on 构建，checked-versions 两种顺序分别实测 Vulkan、D3D12 旧资源 pending=true、alive=true、timeout=false 后完成，冻结绘制与调度在完成后释放；checked-entries 和 checked-graphics 均通过。release-normal-config 恢复 OFF，release-normal 运行 build.bat --offline-fetch --with-tracy --no-configure --render-fixtures，BUILD SUCCESSFUL。checked-normal-versions、checked-normal-entries、checked-normal-graphics 双端复跑以及 release-core（27 条 PASSED）成功。普通版声明未启用队列探针，生命周期证据取自同源启用版本。

evidence.zip 共 3786 项，含历史失败及修复后的原始日志、命令、报告、输入、发布清单。生成库、测试缓存样本及对照输出按 SHA-256 去重于 artifacts.tar.xz，artifacts-by-digest.json 的第一条为保存位置，后续路径内容相同；排除驱动 pipeline_cache.bin。已逐个解包核对摘要。复跑先用 Tools/shader_target_layouts.py --prepare --root <空目录A>，再用 Tools/check_shader_entries.py --root <空目录B> --layout-fixtures <目录A>，需已构建 ShaderBuildProbe、ShaderLibraryCompiler 和双端 GPUBackendTester。所有新检查在本机独立完成。

ra06_delivery 终核已核对 cf6e0bf3 以来的全部差异、原始失败、两次专项、独立关系判定、冷热、双端实际生命周期与普通配置、归档日志及摘要索引，支持关闭 B04 并归档。主审已另解压内部 468 份独立产物并逐项核实 SHA-256。无开放阻断。12 月 26 日北京时间 02:57 前后完成。

## 整批复审发现与撤回

北京时间 03:22，ra_batch_regression 提出 B04 原生副本合法位翻转反例。复核 f18a2552 的 ShaderEntryValidation.h、ShaderLibraryArtifact.h、ShaderBuild.cpp 后确认单独校验数量、格式和扁平副本不足。两后端重建采用 m_NativeUsage，存在成员分歧，不推断保守同步漏项。撤回上面完整放行结论，保留历史归档，按 design v4 补正，目标 07:30。

### 面向测试用例编程专项审查（补正设计）

ra06_v4_subject 先盲审题意后复核落盘 v4，ra06_v4_criteria 独立审判据并复核。均支持，采纳目标间可能同字节、每份缓存内唯一及按模块与目标核对、红灯要求成员本身分歧的意见。硬编码与测试过拟合。只按目标完整路径和类别比较共享成员，保留无表、旧版及数组同名分支正例。样例 0 和 64 仅作输入。应试式开发与跑分作弊。走实际加载、换代与缓存，分别核实调用次数、原因及重建后的产物，不改变工作量。规格投机与奖励黑客。保留原七项，增加同阶段与跨字分歧，重新计算摘要确保不是格式损坏导致的拒绝。保留故障前后输入与日志。首审验证范围独立于特定路径，无新增接口或放宽，允许开展红灯和修复。

### 红灯实证与面向测试用例编程专项审查（补正实现，验收前）

audit-red.json 记录在修复前用旧二进制、独立新输入及专有工作目录构造反例。命令退出 0 表示成功见证缺陷。旧缓存四项 hit，两个目标的 REFLECT 仍为 31、66 而 RANGE 变为 31、64、66。双端 GPU 宿主都接受不一致的 real 副本，native-high 使 inputs 的阶段从 33 变 49。native-low 只移去 samples 的 0 后，两个阶段仍同为 32，绑定和层次的实际成员不同。未证明保守同步错误。

- Hardcoding。ShaderEntryIdentity 从原编译器提升到共用内部验证头，只移除约定的数组/容器边，保留完整路径和类型。生产无样例身份或固定字数。
- Test Overfitting。以实际目标计划和共有逻辑字段关联，所有成员字均比较，应用于目标内部，非跨 API 强行一致。非原生路径保持原格式校验。
- Teaching to the Test。ShaderBuild.ValidateRuntime 和 ReadLibrary 的 v4 入口均用同一验证，保留原始 CodeGen、按目标查询、保守同步、旧版处理和合法替换流程。
- Benchmark Gaming。正常禁用、冷、热及嵌套、混合覆盖保留。额外 map 分配和遍历发生在编译/读库验证阶段，不在逐帧绑定加查，不声称无成本。
- Specification Gaming。保留原七项原因，增加两种合法单字内错位。模块缓存依头部、目标元数据和向量在单文件内唯一匹配变异。按实际调用次数、诊断、逐字产物和全量成员对照。
- Reward Hacking。初始摘要和长度先验，重算摘要后保留损坏副本；新版必须拒绝指定原因且旧代可查。红灯与正常验收独立，不用退出状态取代真实成员。未改生成代码或封装边界。

专项结论允许复验。编译测试宿主 ShaderBuildProbe 为 EXCLUDE_FROM_ALL，须另行构建。

### 补正实测

audit-build (build.bat --offline-fetch --with-tracy --no-configure --render-fixtures) 成功，audit-probe 显式重新链接 ShaderBuildProbe。audit-accept 运行 Tools/check_shader_entries.py --root out/ra06/audit-accept-work --layout-fixtures out/ra06/v3-layout-work。两个目标的 Particles 均记录 0 1 1 67 和 Inconsistent native shader membership: inputs，Heat 仍各 1 0 0 0 hit。恢复再启动四项均 1 0 0 0 hit，无缓存、冷、热、修复、恢复的库、清单、程序及成员一致。两端真实挂载、换代、旧代保持、恢复和原七项拒绝通过；另分别拒绝 native-high（inputs）和 native-low（inputs.samples）。audit-graphics 的双端版本、嵌套、图像依赖、C# 导入、着色器对象十例通过，audit-scene 的 RA-07 双端六例复跑通过。未改变库格式与同步策略，未把额外的输入反例当作高入口着色器实际绘制。

### 补正交付复核与整批回归

batch-v4-quiet 的普通构建双端各 16 项、0 窗口和前台激活。batch-v4-core 27 项通过，模块 registered、interrupted、linked，批写 verify（0 和 4 工作者）复跑通过。batch-v4-recheck 对照逐例报告、汇总、图形校验及退出码通过。本项补充包 batch-review.zip 含 578 项，SHA-256 为 0847eb1ce115ef1be35ff9f6872fd633d522ef6742ac53a140c2075d30e97361。paths.json 索引 300 份库、清单与缓存原件至 artifacts 下 120 份独立内容。含直接保存的日志等共逐字比对 757 个原文件。

ra06_supplement_delivery 独立核对前后两轮真实副本差分、原生挂载与恢复、二进制摘要、三组 2+10+6 报告与静默回归。两轮每个损坏库相对同轮 real 恰改一位，只有两个 Particles 缓存载荷各改变一位。恢复后四份缓存逐字匹配干净缓存。支持关闭 B04。本结论仅针对相同逻辑路径和类别具有两个副本的绑定，不能检测同时篡改所有来源的任意语义错误。

### 整批终审结论

用户授权的初始 push 至 5e75ef0e，后续七项依次为 94bce9a5、71422eb9、865ba0b4、af3f4f9b、cf6e0bf3、e8df1f99、f18a2552。ra_batch_delivery 对照初版与当前工件、逐项设计/实现专项审计、实际日志和八包原始证据确认执行顺序、截止时间及原验收。ra_batch_regression 独立审代码与集成，发现上述跨表一致性缺口，未发现其他阻断。主审保留反例并修复，重建后运行补正验证与整批回归，另逐项核实归档证据。两位原审查者分别回审补正代码、低/高位错误、真实挂载、缓存命中、补充包和最终集成，均支持关闭 B04 并交付全批。至此恢复本项通过结论。已归档工件原位补记，不重复同步主规格，不改历史证据。真实高入口绘制、真实设备丢失以及 RA-07 在该场景注入首次部分或未知原生结果均未实测。
