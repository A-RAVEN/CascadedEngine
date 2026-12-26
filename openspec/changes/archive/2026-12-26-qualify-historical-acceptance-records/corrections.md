# 五份历史验收的补审说明

[回到交付索引](../../../../docs/testing.md#historical-acceptance)

2026 年 12 月 26 日按 4647cdef 留存的归档和 Git 历史补审。所述测试结果来自当时工件记载，未重新执行或评分。原勾选、失败记录和修订前条件均保留。下列路径以仓库根为起点。

## A10

**三角形与窗口验证 · 撤回整体验收**　[2026-08-23-fix-vulkan-api-correctness 原件](../2026-08-23-fix-vulkan-api-correctness/tasks.md)

原始依据见 `889e47e32:openspec/changes/fix-vulkan-api-correctness/tasks.md`。Vulkan 三角形应在无窗口模式下至少渲染 100 帧，无崩溃、无验证层错误。窗口模式还要显示正确，调整尺寸后能继续运行。

8 月 23 日归档记载，5 帧用例在清理时崩溃，100 帧用例在运行中崩溃，窗口测试受阻。Debug 复验还记录了 04007 和 07312 两个已知验证错误。基线也在相同阶段崩溃，只能说明这次对照未发现新增的同类崩溃。

8 月 26 日的后续记录支持另一版本的退出结果。它没有补齐当时的画面、窗口缩放和零验证错误证明。

初版 tasks.md 第 76–82 行，归档第 78–86 行。对照提交次数 1444 后的访问异常与已知 VUID，区分无新增和零错误。窗口路径还包括 OutOfDate 处理。

## A11

**单项退出与整组退出 · 撤回整体验收**　[2026-08-23-fix-vulkan-test-crash 原件](../2026-08-23-fix-vulkan-test-crash/tasks.md)

原始依据见 `a90472acd:openspec/changes/fix-vulkan-test-crash/tasks.md`。初版要求 Vulkan 单帧、100 帧和窗口运行都无崩溃和内存错误。修订又列出 200 帧、4000 帧、手动关窗和验证日志。退出要看析构后的进程退出码及新增转储。

早期记录写了双后端回归通过。8 月 23 日复验中，单跑 TestIMGUI 时 Vulkan 1 帧、D3D12 200 帧均正常退出且没有新转储。Vulkan 七项同进程 200 帧却在清理时因 VMA 泄漏中止，退出码为 3。D3D12 整组也记录了窗口销毁异常。

原故障未再出现、特定信号量报错消失，各自只支持对应修复。4000 帧的泄漏和窗口退出另案处理。8 月 26 日的整组退出记录不能覆盖这些分支。

初版 tasks.md 第 20–22 行。34ad8302 同路径第 24–26 行含 200 帧无 VUID 要求，e8595ace 第 35–40 行仍未勾选，注明 JSON 写于上下文析构前。归档第 9、15、30、34–40、62 行保留早期 1/200/4000 帧说法和后来的复验。非空日志中 00067 为零只覆盖该项。4000 帧未据此指定退出码。

## A12

**计时、遮挡与管线统计 · 范围授权待核**　[2026-11-01-vulkan-gpu-queries 原件](../2026-11-01-vulkan-gpu-queries/tasks.md)

原始依据见 `01a851d83:openspec/changes/vulkan-gpu-queries/tasks.md`。时间戳回答每个 Pass 花了多久，遮挡查询统计一次绘制中通过测试的样本数。初版要求两者并列，还要求把时间戳接入性能分析。提案列出管线统计，任务同时要求统计池并排除统计查询，原边界有歧义。

11 月 1 日归档的 11 项任务覆盖 Vulkan 和 D3D12 的逐 Pass 计时。显式计时可按队列回读纳秒结果，普通提交无需为此等待。逐次绘制的遮挡结果与计时用途不同，性能面板也需要单独处理时间轴。

这些技术理由解释了拆分。现有材料尚无法核实用户是否批准移出原范围。该次交付不能证明遮挡、管线统计或原性能分析接入完成。

初版 proposal.md 第 9–12 行和 tasks.md 第 5–6、14–22、29–31 行。保留 1.4 与第 6 节的区别，不据此判定统计查询漏做。4d149958 调整两端查询现状和范围，5edba5ff 归档 proposal.md 第 30–32、45 行。未证明用 GPU 时间戳替代原 profiling 输出或接入面板。

## A14

**提前结束帧与分配成功 · 撤回分配成功结论**　[2026-07-05-fix-cmd-buffer-alloc-failure 原件](../2026-07-05-fix-cmd-buffer-alloc-failure/tasks.md)

原始依据见 `4b1da72de:openspec/changes/fix-cmd-buffer-alloc-failure/specs/command-buffer-lifecycle/spec.md`。命令池重置后，首帧应拿到有效的命令缓冲句柄，此后每次复用都要成功分配。

7 月 5 日的记录显示，VMA 分配别名池失败后提前结束了帧，避免触发原断言，清理时仍崩溃。这能证明失败得到处理，无法证明成功分配。

7 月 14 日确认别名池分配成功，但仍有图像未绑定内存的 01020 错误。8 月 26 日另有正常退出记录。两者都没有逐帧核实上述句柄。

初版 specs/command-buffer-lifecycle/spec.md 第 12–22 行、tasks.md 第 15–21 行。归档 tasks.md 第 15–25 行只支持错误传播、未提交 fence 的保护和推迟取得交换链图像。参见 [7 月 14 日池分配记录](../2026-07-14-fix-vma-aliased-pool-allocation/tasks.md) 第 40–42 行。

## A15

**生成头与真实编译 · 范围授权待核**　[2026-09-20-engine-codegen-framework 原件](../2026-09-20-engine-codegen-framework/tasks.md)

原始依据见 `a23b633a:openspec/changes/engine-codegen-framework/tasks.md`。生成器应识别真实项目类型，由使用它的编译单元包含生成头并检查布局。删头或类型漂移时应当构建失败。

9 月曾尝试注册真实句柄，之后撤销注册并改用合成样本验收。当时担心项目头变化会连带破坏框架测试，类外标注也只支持成员全公开的类型。旧记录转述了本轮移除项目类型的决定，尚缺能核实授权范围的原始对话。当时在合成样本上使用的通用 ABI 守卫只核对字段数与类型名指针非空。另有测试单独检查名称或偏移，仍无法证明真实模块依赖生成头。

10 月 1 日归档的独立工作记载测试运行于 9 月 20 日。Rendering 对 GPUBufferDescriptor 检查了真实消费和删头失败，类型漂移也会被生成物比对发现。只编译 CoreTests 会漏过消费端缺头。这组证据单列，不能回填旧验收。

初版 tasks.md 第 42、52、198、231 行，修订见 e7eed3b5。归档第 5–12、221–224、325、345、706–718 行，删注册宏后原有标注仍可触发生成。合成守卫见同期 specs/codegen-framework/spec.md 第 60–62 行与 124b5379:CACore/header/CodeGenMeta.h 第 116–127 行。独立断言见 e7eed3b5 的 Test/CoreTests/CodeGenMetaTest.cpp 第 64–69 行和 EmitReflectionTest.cpp 第 59–60 行。Round 7 对用户决定的转述与后续清单处理的实现决定需分开。[后续接线记录](../2026-10-01-wire-codegen-real-type/tasks.md) 对应 cde6131f，第 58、62–71 行区分生成比对与消费编译。现行 Interface/RenderInterface/private/GPUBufferDescriptorReflection.cpp 第 34–54 行另断言两个字段、名称和偏移。单看字段数不能验偏移，通用守卫对类型名只查非空。参见 openspec/specs/codegen-framework/spec.md 第 40、70–71 行。

## 共同证据边界

[8 月 26 日清理记录](../2026-08-26-fix-teardown-resource-lifecycle/tasks.md) 第 44–45、127 行区分任务与复跑。Debug 双后端各跑七项 200 帧，均记载退出 0、无新转储。该结果只支持该次进程清理。旧入口 `ab38bcfd:Test/GPUBackendTester/Main.cpp` 第 1209–1221 行在运行后统一返回成功。缺少逐项结果时，不能推断所有断言均通过。

A12、A15 核对了仓库版本、两案说明和本机仍可检索的本项目历史。输入历史含 GPU 查询提案、范围探索和 CodeGen 执行请求，未覆盖完整往返。可用的项目会话索引晚于相关决定，项目记忆和工件转述不能代替用户原话。无法据此确定对撤出具体验收项的授权，也不据缺失认定未授权。两项继续待核。
