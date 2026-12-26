# RA-09 · 北京时间 2026-12-26 12:30 截止

基线 e004e88e，A03。只用本机，无登录。a9_subject 先据原题指出同端换号、跨进程 token、默认值歧义，a9_criteria 独立指出离屏图不含窗口、按类型挑首项会掩盖错位、错误仅看异常会假通过。核对 ShaderResourceHandle、NativeResourceRef、GeneratedGraphTest、UserScript、Main、生成物及主规格后采纳。首版没有规定独立帧形式、真实窗口入口、错误载荷细则，v2 明确且保留原判据。

## 面向测试用例编程专项审查（设计）

- Hardcoding。仅构造声明定义协议，历史编号仅作独立测试参照。禁止按资源名选编号。
- Test Overfitting。调序、改名、异值夹具、Buffer 同受约束。无顺序回退。
- Teaching to the Test。两后端真实重放，对比原对象与固定位置，错误输入查未调用与恢复。
- Benchmark Gaming。原工作量全留，增加独立图，无性能结论。
- Specification Gaming。保留所有已发布工厂和传统块、图、直绑，不以捕获任意异常代替正确诊断。
- Reward Hacking。独立旧格式、合法活对象单变量破坏，留存失败与命令。
- 封装。托管探针使用所持对象，原生从公开图读回，不跨表或改写资源状态。待双方复核后开工。

a9_subject、a9_criteria 均复核 v2 支持开工，strict 通过。附图执行必须与原像素读回隔离。设计专项通过。


## 面向测试用例编程专项审查（验收前实现）

- Hardcoding。沿 CodeGenMeta → ShaderResourceHandle、NativeResourceRef → buildValueTypeInfo 检查。声明为协议值，构造直接初始化项、真实 enum 归属和数字交叉检查，已去除 pickKindConstant 和对象序表。Local 不导出。图只选择支持的参数类型，未另配对象编号。
- Test Overfitting。真实头中窗口先于纹理，参数 surface/source。Transit 使用另一命名空间、多枚举、间断编号与零对象通道，使用真实绑定接口，未授权类型拒绝。构造只支持可按值/const 引用重建、可省略尾 bool，须直接初始化枚举；重载或签名冲突拒绝，无法安全推断的不猜。Buffer、数组、容器、map 同路。
- Teaching to the Test。工厂、直接 thunk、appendCppValueClassReconstruct 及生成的 channels.json → graph_records 共用映射。检查 Record Access、保活、回滚和异常。测试输入只在夹具、GraphBuilderProbe 与 tester，调用实际表、生成命令、旧记录重放和后端。headless 使用现成 HiddenWindows，仅隐藏真实窗口，无离屏替换窗口。
- Benchmark Gaming。原两 pass、原计数与像素保留。历史和新图执行在原读回后，额外等待仅测试清理。运行时增加载荷分支，构建产物按字节比对，不作性能宣称。
- Specification Gaming。维持工厂、默认字段、旧块和 GPR2。守卫支持借用，名称按长度。生产失败不回退、不交半个 pass。非法载荷和对象解析有不同错误。检查器未放宽。
- Reward Hacking。baseline.txt 来自 e004e88e 对应生成物，与独立手写帧互证。存活目标分别提供 token 与地址。坏输入查参数、代码、调用次数或 pass 顺序，合法恢复。保留 devbuild 的失败，ShaderStruct 直接值参数使用 BAD_BLOCK_PAYLOAD 时缺少常量，改按值类使用情况生成错误常量，原检查项不变。probe1 用临时生成物试跑，不作为正式通过依据。
- 封装。ScriptRenderTarget 在模块内提供与离屏目标同类的读数，原生通过图公开访问器核对，无新增跨模块测试 API。所有者由托管探针保活，按既有 GeneratedGraphTest 的借用提交模式等待。静查未见开放红线，A03 仍需实际验收及独立复核。


### 构建与中间验证

- dev2 已生成 53 个接口，channels 对三类与异名类成功，13 个预期拒绝，graph 51 条命令及损坏元数据拒绝，bindings 通过。core 27 项通过。origins 在临时目录验证扩展包与误标、错位、桩、锁定错误反例。
- dev2 最后返回 1，无编译错误行，日志到 160/161。origins 在同一时段调用 build.run_msvc，与主构建共用 tmp/_build_run.bat，二者结束时间仅差约三秒且现场脚本已不在。不能据此唯一归因。保留原始失败，后续不与构建并发运行 MSVC 判据。dev2 不计构建通过。


dev3 串行构建通过。core2 27 项及 triangle2 双后端通过，generated2 双后端在 CheckLateHandleFailure 失败。复查输入为已成功解码第一条 draw 后第二条绑定空 GPUBuffer token，既有判据明确要求 1011，首轮新逻辑走了 13→1010。复合断言本身不足以判定图或引用计数发生变化。保留失败，按 v2.1 复审，不改旧判据。


a9_subject 与 a9_criteria 复核确认 v2.1 可执行，strict 通过。基线未知编号曾归入 1011，本次明确归 1010 是对非法输入的新分类，合法对象通道的零句柄恢复原 1011。六项专项设计复查通过。无按样本特判，新增传统块同类负控，执行工作量不变，保留旧断言和失败。


### v2.1 验收前专项复查

Hardcoding、Test Overfitting：只依据 Object 载荷和解析器能力处理缺失 token，Reader.object 原本按零值返回空，传统块显式拒绝缺失解析器或零 token，前置名称检查仍拒绝混载。Teaching to the Test、Benchmark Gaming：未改 GraphCapacityTest 或删减两端工作量；新探针精确查 1011，传统块 vector 和 map 分别造完整零句柄坏载荷，检查原实现计数。Specification Gaming、Reward Hacking：保留原图引用计数、错误码与失败文件，不把新增 1010 分类冒充历史行为；两端需重测。封装未变，专项复查通过，验收待跑。


### v2.1 结果

- build4 日志 BUILD SUCCESSFUL。channels4 核对三类和 Transit，13 项错误声明均按预期原因拒绝；graph4 核对 51 条命令、传递、声明默认、确定性及损坏元数据。RA-08 完整身份与桩反例见 origins，最后生成仍经完整绑定判据，stamp4 40 个输入、309 个产物内容均与清单一致。
- core4 27 项通过。triangle4 两端原有三角形像素、提交、等待均通过，附图各核对四个实际实例并执行，9 个错误记录精确拒绝，未改变历史 pass。generated4 两端通过，包含原迟发错误、引用计数、快照与逐字节图像，原测试文件未改。
- out/ra09 原始命令、时间和退出码及读数归集到 evidence.zip。仅声明已覆盖的协议、对象与后端，不外推到跨进程复用 token 或任意自定义构造。待交付复核。


最终工具串行重跑 origins4 通过，artifacts 为实测文件时间与摘要。证据包 93 项，CRC 通过。兼容边界为传统块所有值字段（包括容器成员）保留已声明的不携带载荷的 Invalid，不新增逐字段可选性模型；GPR2 和直接实参拒绝该状态。对存在构造的非法通道报类型和签名，枚举多出没有对应构造的状态时只能报所属类型及缺少构造。历史样本恰好正确，修复的是声明顺序变化导致的条件反例。


a9_delivery 独立对照 e004e88e 至 v2.1、原始日志和 93 项文件散列，确认未降级，无开放六类红线和封装问题，支持归档。Transit 只验证生成与工厂输出，实际编译及运行是调序后的生产头。A03 关闭。
