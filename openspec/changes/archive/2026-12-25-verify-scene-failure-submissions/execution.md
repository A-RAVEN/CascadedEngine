# RA-07 执行与审查

北京时间 2026-12-26 开工，目标 08:45。基线 e8df1f99。原 A06 仅旧探针经 GameSession 重抛，A07 成功数无法证明未提交。缺陷开放，未断言坏图曾实际提交。

## 面向测试用例编程专项审查（设计）

ra07_subject 独立审原题与材料，ra07_criteria 独立审判据。两者初审均要求修订。对照 SceneRuntime、SceneRenderer.Snapshot、RenderViewport.Draw/Finish、Host、双端 ExecuteGraphDeferred 核实，采纳双开关关闭时独立驱动、真实接受结果、图身份与当前日志区间、去重隔离、坏网格排在有效项之后、同会话恢复、拒绝假通过的建议。criteria 最初建议混合坏路径停整图，核对 shader-library-mounts 与 mesh-shader-failure-routing 后审查者撤回，按主规范保留正常批次。双方复核 v2 通过，openspec validate --strict 通过。窗口通过 tester 转发隐藏，生命期覆盖模块销毁。原生只在角色事件回调中读取公开图结构，避开 create 中夹具自测图。实现与实验尚未执行。

- Hardcoding。名称、UUID、路径和先后只作输入。产品不得用它们改变行为。
- Test Overfitting。更换路径、非首实体、两种表面及局部错误需沿同一入口运行。
- Teaching to the Test。开关只收集或驱动夹具，普通对照两旧开关关闭，依然从正常视口取证。
- Benchmark Gaming。保留真实上传、清屏、呈现与像素，不推算加速。
- Specification Gaming。保留原先加载、生命周期、网格与局部失败契约，消除原来要求重抛的错误假设。
- Reward Hacking。原生 Span 独立印证角色与次数，拒绝已交后错、未知结果、缺失和串帧。仅实际图主人的公开提交接口取结果，tester 不改状态。v2 可实施。

## 面向测试用例编程专项审查（实现，验收前）

静态逐项检查 GameSession.Render → RenderViewport.Draw、RenderAutomatic、Finish → SubmitOutput、ScriptRenderBackend.SubmitGraphCore，Host.Tick、SceneProbe、两份 MeshRenderGame 夹具、Main.cpp、SceneSubmission.h 和生成的普通结果绑定。未改生成器、配置或后端。首次 dev 构建发现夹具变量 input 与形参重名，改为 draft。red-build 保留 GameSession 的旧重抛，Vulkan red 两项均退出 1。图记录与原生执行对应，窗口两张清屏、离屏一张清屏，Tick 分别由应得 3、7 变成 4，异常记录点名资源。随后移除三行重抛。旧失败证据保留。

- Hardcoding。产品用 OutputKind 区分私有视口所有者职责，无资源名、数量、样本尺寸准入。测试夹具构造资源与输入，隐藏窗口通过公开 IWindowSystem 转发到真实对象。
- Test Overfitting。对任意视口输出都按状态、错误、接受次数处理。网格同 UUID 改路径、顺序，坏条目且仍有有效批次走正常提交，不限定错误只有一种。
- Teaching to the Test。Host 的跟踪只记录，无开关控制重抛。两个旧变量关闭仍经 OnUpdate→加载注册→相同 GameSession，独立原生 Span 按图身份交叉验证。
- Benchmark Gaming。未移除原上传、清屏、WaitIdle、呈现、读回。观测有日志成本，非性能实验，无性能结论。
- Specification Gaming。保留旧断言的往返、生命周期、4 类网格与错误原因、相机、missingBlock、像素和辅助计数。只撤销旧额外异常要求。同一普通结果 API 保留 deferred、无额外重试。
- Reward Hacking。严格数值解析、帧号与视口匹配、按序逐次配对，Validate 原样复用在错误副本上。Native 只复制角色 Span 的公开图结构。异常码与正常帧数可能撞值，另核新日志、异常槽、帧末记录。旧证据与负例均保留。

静态结论可进入真实验证。探针只覆盖 tester 当前宿主线程上的图调用，不外推至异步自定义用户脚本或 GPU 完成时刻。A06、A07 仍待运行与复审。

### 实现复核补记

fix-build 后 r1 双端通过。复读原 11490 行后将修复行为从重开场景改回修改当前实例的 MeshPath，保持同一个激活实例内的重试覆盖。非首位错误提前到索引错误之前，保持每种输入的双模式覆盖。额外核对两开关的实际状态，已交后失败反例同时重排序号和结尾计数，防止仅因序号重复被拒。六项复核无新增样本准入、生产分支或验收降级，原判据不变，后续以 build 和 accept 的结果为准。

## 真实验收与待复审结论

最终 build.bat --offline-fetch --with-tracy --no-configure --render-fixtures 成功。accept.json 保存驱动源码与参数，accept-work/ 每例隔离，双后端 RelWithDebInfo，quiet 守护进程，窗口例真实隐藏交换链，网格例 --suite quiet。每端 TestCSharpScene 当帧记录 10 次原生图调用，42 条反例拒绝；TestReferencedSceneMeshes 16 次，152 条拒绝。四份独立 report 均 pass，校验日志无图形 API 错误。反例为真实记录副本，非后端故障注入。每个 API 分别有两个坏 shader 帧、两组五个坏网格帧，均没有场景图提交，宿主各自清屏，旧开关全关时与启用时的当帧资源诊断一致。相同会话恢复并读回，各 2 次，混合缺条目及 missingBlock 各保留三个有效批次并读回。未测试真实设备丢失和桌面抢焦点分支。撤回旧 Tick 必须重抛和由成功帧数独证零提交的历史结论。A06、A07 可交独立复审。

## 集成回归

同次普通构建运行 Tools/run_gpu_regression.py --suite quiet，Vulkan、D3D12 各 16 例，均 0 可见窗口、0 前台激活，包含 TestViewportGraphLifecycle、TestProjectRenderPipelines 及场景网格。CoreTests 27 行 PASSED，ModuleLifecycleTests 三阶段、SyncIOTests verify 0/4 工作线程通过。附加核账脚本第一次把标准回归文件名写成了专用驱动的 report.json，读取失败。按真实 results.json 修正后对照原来的 32 份报告、汇总、图形校验和退出码通过。batch-reconcile、batch-recheck 和 batch-quiet 下的原始记录均保留。

## v3 专项重审

ra07_delivery 阻断显式输出在 Partial/Unknown 后可重复执行。核对 NativeRenderSugar 原 SubmitGraphCore 和 project-render-pipelines 后确认，修订 design v3 与任务 3.6，严格校验通过。ra07_subject、ra07_criteria 再次独立审查均同意。沿用原六项审查，新增风险为仅凭黑色读回误判、用成功后重交覆盖未知结果。首次调用前按帧无条件置位，所有显式输出生效，不按夹具阶段、图对象或结果特化，合法独立图不变。两种重试各报当帧拒绝，并交叉核对原生、角色、帧数与下一帧像素。Partial/Unknown 的阻止重放按控制流另审，运行用例不夸大，保留原工作量与历史记录。阻断未关，允许实施修复。

### v3 验收前实现专项复核

Hardcoding 与 Test Overfitting。仅 ViewportLifecycle 使用 retry 造输入。Frame 在 Bind 时固定，Live 受当前同步回调约束。所有显式视口图统一使用当前帧 OutputAttempted，按帧隔离，独立工程图不受影响。Teaching to the Test 与 Specification Gaming。逐行核对 NativeRenderSugar.cs 1796、1898–1925，先检查 Live 和尝试标记，验证与物化成功后、任何原生输出之前置位。结果、Partial、Unknown、原生异常及失败返回均不清除。Submitted 只在正常接受后置位。自动图仍由宿主独占，不允许显式提交。检查无跨模块改写。Benchmark Gaming 与 Reward Hacking。未删除原有场景与生命周期工作量。保留 partial、skip、下一帧恢复读回，retry 记录两次实际非零拒绝及原因并由当帧诊断传回，按角色、序号、身份和原生结构核实恰好一张工程图及一张清屏。收紧坏着色器原因和混合材质读回身份比对。成功后重试本身无法区分 v2 与 v3，部分或未知后的防重放依据为上面的无条件置位控制流。可复验。

## v3 放行

v3-build 成功，v3-accept-work 六份独立报告通过。双端每端 10、16、2 次原生记录，分别拒绝 42、152、11 个反例。TestProjectRenderPipelines 的 retry 帧两次返回 1，工程图与宿主清屏图各成功一次，成功帧数保持 2，黑色读回，下一帧恢复到 3。batch-final-quiet 两端各 16 项、batch-final-core 27 项、模块三阶段与 0/4 工作线程批写复跑通过，batch-final-recheck 重新核对 32 份独立报告及日志通过。evidence.zip 保留上述最终结果、早期红灯、修订过程和命令。

ra07_delivery 回审 v3 核对完整差异、宿主与夹具 DLL、六份报告、图记录、两种拒绝、诊断和图像，并再次独立确认 Partial/Unknown/异常不会撤销已尝试标志。支持关闭显式提交回归、A06 和 A07 并归档。无遗留阻断。真实后端部分/未知结果未在该显式场景强制注入，失败后防重放属静态结论。
