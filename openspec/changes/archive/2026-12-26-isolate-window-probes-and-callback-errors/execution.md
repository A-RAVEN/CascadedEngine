# RA-10 · 北京时间 2026-12-26 14:30 截止

基线 016aa725，A17、B05、B06，当前 PC 无登录。a10_subject 独立首读指出脚本常驻窗、先未绑定和假回收混杂，a10_criteria 指出缓存依赖探针、直接释放脚本表面、标量返回假绿、注册后报错和文本截断。核实 Host、UserScript、生成桥、主规范、旧 D5/D9、窗口测试入口后按 v2 采纳。

## 面向测试用例编程专项审查（设计）

- Hardcoding。窗口约束来自签名元数据；脚本窗业务与自检按来源区分，固定尺寸和错误输入不作准入条件。
- Test Overfitting。异名、同名镜像、数量变化、先调其他查询与跨实例反例防特判。
- Teaching to the Test。普通真实窗口与显式驱动分跑，保留原 C ABI、生成桥、原生调用计数、关窗后的恢复和错误负控。
- Benchmark Gaming。保持脚本与泵帧，不用减少自检宣称性能收益。
- Specification Gaming。主规范优先于旧 D5 狭义路径，注册前拦截，释放不丢清理，长文本不截断；不删原负例。
- Reward Hacking。检查真实调用、失效、计数及原始报告，保留错配注入与失败，不只查日志存在。
- 封装。测试只用公开接口和宿主自有绑定，生成器不访问窗口私有实现，不新增测试 ABI。待双方复审。

a10_subject、a10_criteria 已静态复核 v2 并支持开工。保留首次未登记的 LastError 基线；置空与替换拒绝后原委托仍活，Dispose 则相反。strict 通过，设计专项通过。


## 面向测试用例编程专项审查（实现，验收前）

- Hardcoding。Host 的双表绑定、脚本调用、事件和关闭不再取决于读数标志；主动输入与临时窗归 Host.WindowProbes 的显式驱动。真实脚本窗继续由 UserScript 决定。检查器按调用来源与计数，不把 320×240 作为判据。索引来自 BindingContracts → BindingDeclarations → MethodSignature，检查同一接口计数、参数和错误码，生成逻辑不认 GetMonitor 名字。
- Test Overfitting。WindowLifecycleTest 绑定前后、回收后及重绑实测；CoreTests 用动态边界；同名夹具无计数和有计数都不施加约束，ReadAt 第二参从声明取得。错误交付由所有实例方法共用入口，排除静态方法、旧注册伴生和错误读数；长中文、连续抛错、其他实例与线程为反例。
- Teaching to the Test。TestCSharpWindow 真实系统与 TestCSharpWindowCallbacks 可控实现分开；两者都通过生成表与宿主，不以夹具回收代真窗。窗口计数副作用、回调触发次数、借用失效、清理与绑定调用在程序内验证。保留旧 C ABI 回调测试。
- Benchmark Gaming。普通模式保留脚本和事件，测试模式仍跑旧负控，未作性能主张。待交付检查有同步成本，只有错误文本需动态扩容。
- Specification Gaming。BindingCallbackState 按接口实例隔离，原子检取注册线程上的错误，连续文本顺序聚合，普通调用先拦截；替换和置空拦截不释放旧保活。有效注销后再交付；Dispose 检查线程和重入，保存异常后清理余项和租约。1003、1004、1005、1006 及关闭不变。原始异常文本按 C 字符串约定。
- Reward Hacking。原 Tools/check_window_system_bindings.py 与 binding 身份检查不改，保留两项错误注入和原始报告；末次窗口数量、日志成功行都不足以证明路径。检查实际次数、错误恢复和两端读数。
- 封装。真实转发只用 IWindowSystem，FakeWindowSystem 移至共享测试夹具。无新增测试专用生产契约，AST 参数标注不改 ABI。静态检查通过，三项待运行和交付复审。


## 交付初审阻断及设计专项复核

dev、core、index2、runtime2、origins、graph、channels、release 完成，首次 runtime 汇总少传 CASCADED_GS_TRACE；修正同次脚本日志筛选、stderr 和参数后重测。a10_delivery 指出两个同 self 表面保活错误、setter 回滚、嵌套双报、Shutdown 中断清理、局部量碰撞和两段式绕过、单换系统及已回收窗口暴露。静态核实后撤回初轮放行依据，按设计 v3、v3.1 逐项阻断修复。a10_subject 与 a10_criteria 独立复审支持，按原 CursorEnter 置空后的有效计数 9→9→7，核对 stderr 而非进程码；用 Debug 自检及同接口两段式回调。六项重审沿用本项原审查，并排除按测试事件计数定义正确性的风险，禁止替换旧负例或以最后清零掩盖过程中泄漏。不更改 ABI。

### 实现专项复核 v3.1（验收前）

按六项重查。CodeGen 的 entryChecks 由参数签名避让局部名，三类伴生与普通 thunk 都在实际业务前调用，不依赖样本名字。回调按接口、self 和槽号移交 GCHandle，Prepare / Finish 在 setter 成功后才撤旧，错误回滚，线程错误槽随回调压栈。Host 同查两个实例，关窗撤销借用，Shutdown 保留已 Dispose 报错继续清理。对只在最终清零的实现，驱动在中途检查真实存量、装卸失败后的委托调用和旧表面释放；嵌套捕获后检查泵与后续查询，保留旧负控和原始失败。未改工作量指标、未给测试名专用生产分支、未改 ABI 或放宽判据。新增系统查询、保活登记和回调状态同步有成本，无性能结论。待重编重测与交付复核。

index3 实际生成编译、两种伴生取错优先级、非空输出哨兵、合法反序列化、局部名及 8 个诊断通过。fix3、core3、stamp3、script3、graph3、channels3 通过。runtime3 普通和实窗通过，双后端每个回调进程在 system-only 阶段均失败。到这里已覆盖两次失败 setter、8 个错误与旧保活清理。核对发现 systemC 是空系统，未满足原始自检“本系统至少一扇窗”。保留断言、固定编号 1 不动，在系统 C 上真实建窗并以该系统的窗口触发回调。重新检查六项，调整仅恢复既有自检前提，不变更验收标准、ABI 和业务输入，继续记录反例和实测。

runtime4 的普通、两类负例及正常关停均符合，异常关停实际为 4 且保活归零，但原始 stderr 中文变成字面问号（原文件 Managed shutdown failed 后 ??9-），两端明确判失败。按 v3.1 全文要求将关闭异常及顺序记录写入 UTF-8 stderr，不改全局编码，所有内容统一处理。六项复审保留全文比对及正常输出，继续原测试，不以返回码替代文本。

## v3.1 验收证据

- A17。双后端 runtime5 分进程执行。TestWindowLifecycle 的未绑定 Tick 后九个阶段覆盖初绑、稳态、关闭、真实回收、关闭时单换系统、继续、换窗、再次关窗、只留脚本窗。脚本首次成功绑定一次，默认路径不主动做负例与重开。TestCSharpWindow 另核对 1001 后成功、显示器、借用失效、关闭前后与再建回收。script5 的 TestScriptHost 独立执行。未验证平台重复利用同一原生地址而无任何登记变化的外部行为。
- B05。index3 生成并编译异名方法、同名无约束接口、冲突形参及含回调的两段记录返回。越界禁止业务调用，旧错误只交付一次，恢复后原始字段解码一致。core3 27 个 PASSED，包含 WindowBindingsCompileTest。两种监视器负控各在 D3D12 和 Vulkan 上由旧检查器拒绝，错位 1600→1601 或缺少 -1、count。
- B06。TestCSharpWindowCallbacks 用可控事件源真实穿过绑定，十类参数核对、原 1003/1004/1005、替换拒绝、置空拒绝与恢复、跨租约置空/替换/释放、长中文、泵内双错、嵌套交付、单换系统和重绑。runtime5 按原始 stderr 核对关停的正常 0、挂错 4，全文、旧委托不再触发、剩余保活为零。测试器本身两种都正常退出。没有声称自动触发真实 OS 全部输入事件。
- 修订期间的每轮命令、未通过的报告和对应脚本保留在 out/ra10，证据随本项压缩存档。验证不依赖外部设备、登录或性能对比。

### 第二次交付复核与 v3.2 设计专项

a10_delivery 核对 v3.1 及 runtime5 确认初轮反例已修复，另发现缺半张表会残留旧系统、测试脚本访问 build 私有 helper。保持阻断。复核原始 Host 与注册表，a10_subject 和 a10_criteria 均支持 v3.2，补充原生诊断为空和非空两种恢复，反查固定数组两层粘性。Hardcoding 不匹配诊断文本决定清理；Test Overfitting 同地址和只换一端都测；Teaching to the Test 经真实表和事件看撤销；Benchmark Gaming 保持原工作量；Specification Gaming 不移除未登记诊断或旧正负例；Reward Hacking 保留失败和输出，不能只检一轮成功。统一公开编译包含目录查询，同时修正 RA09 检查脚本调用并重跑。debug3 的 C1128 保留，按原验收重试。

### 实现专项复核 v3.2（验收前）

改为 ReleaseWindowPair 同时撤回旧借用、系统、回调和关联表面。不能呈现时只停用依赖窗口的入口，未绑定及离屏仍保留原流程。托管单独存半绑定错误，原生不再缓存覆盖托管诊断；确认既有独立原生来源。空与非空原生基线、多次查询、同地址恢复、原先闭窗及两类缺登记均通过公开注册表构造，真实触发确认注销；执行前代码检查无文字或编号匹配通过的生产判据，不删旧用例、不改变工作量或伪报；build.binding_includes 公开同源工具函数，RA09 与本项均走公共入口。各项待重测。

v3.2 首轮 fix6、core6、script6、runtime6、reverse6、stamp6、channels6、index6 通过，交付复核确认前两阻断均消除，新发现回调恢复复读写成只能空串。TestCSharpWindow 在同进程预先制造 9999 时，复读必须仍为原来的非空基线。按 v3.2 双基线标准纠正这个测试过拟合，保留独立运行并补同进程按原顺序执行真实建窗再跑回调。仍须原样恢复且实际触发，不改变任一生产分支或旧独立判据。地址限制精确表述为已关闭原生地址被新窗复用，且中间宿主未观察到另一不同地址时无法区分，包含中间只有空登记的情况。

### v3.2 复验

保留两次读取，第二次逐字对照 baselineError。新增 TestWindowSharedHost 同一进程先 TestCSharpWindow（未知编号）再 TestCSharpWindowCallbacks。独立进程的空基线与已有原生错误的同进程均验证。native7、runtime7 两后端各 7 组，包含 2 组预期拒绝，正文触发次数、借用失效与保活按原判据检查。debug6 增加 CL=/bigobj，BUILD SUCCESSFUL。host6 为同次 Debug bin 的隔离副本，记录文件哈希，避免动工作区运行文件；按原 check_csharp_host_failures.check_scenarios 观察 3/3/3/3/1，托管异常明确返回 4、无新崩溃转储。以上不是物理平台全部输入事件测试。

origins7 身份、槽、编译及预期拒绝均过，release7 使用 build.bat --offline-fetch --with-tracy --no-configure --render-fixtures，BUILD SUCCESSFUL。保留编译器和托管工程警告。runtime7 的三份原生哈希与 artifacts7 一致，artifacts6 至 7 仅 GPUBackendTester 发生变化。证据压缩包 727 项，含命令、脚本、输出、失败、两端报告和原始 stderr，校验无损。
a10_delivery 最终独立复审核对共享宿主双基线、七组报告与五项负例原件、产物、构建和身份检查，支持归档。A17、B05、B06 已逐项纠正，六项及封装阻断均关闭。
