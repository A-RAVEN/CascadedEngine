# GM-10A 执行记录

2026-12-26 17:52 北京时间。起点 b488d716，工件 a492a1e8。各项目标时间按 UTC+8，26 日 A 19:00、B 21:00、C 22:30，27 日 D 01:00、GM-04 02:30、E 04:00、F 06:00。整批复审到 07:00。原有 3D 修改保持独立。当前 PC RTX 4070 Laptop、621.47，检查时约 5900 MiB 空闲。证据根 out/gm10/a。

## 开工前设计专项

gm10a_preflight 初审、gm10a_inputs 负载与 gm10a_criteria 判据独立初审，核对 GPUGraph、D3D12 转换、分配与实际读回限制，三方复核 A1 通过。采纳分开纯附件与采样读回、左右绘制、真实阶段注入、Finalize、深度视图、无效尺寸与设备错误分类、Prepare 未绑定异常即时回滚。GM-07B 原 16+4 场景保留。对照设计六项逐项复核，禁止从样例、图名或进程条件改变生产行为，复审认可。纯附件不直接读像素，使用同前缀的独立外部输出。真实设备丢失不注入。

## 验收前实现专项审计 A1

|对象|图内实际规则|不同样本与风险|
|---|---|---|
|颜色|RT 置 ALLOW_RENDER_TARGET，SRV 不影响此位|RGBA16F、奇数宽同样放置，不能把无采样转成 DENY|
|深度|DSV 单用为 typed + DS + DENY，采样用 typeless + DS，视图分别 typed|D16、D24S8、D32、D32S8 按格式族，深度 UAV 非法|
|复制与 UAV|Copy 单用不附加标志，UAV 由真实用途触发|Finalize 与实际 shader 访问分开，校验纹理与结构化 Buffer|
|外部|保留 accessType 分支，采样深度匹配存储和视图|检查原有外部资源与别名用例|

- Hardcoding。逐项读 Prepare/Finalize、LocalResourceManager、InterfaceTranslation、AliasedMemoryAllocator、GPUResourceStates。限制来自维度、结构化步长、对齐和设备能力，图名与 321、2048、257 不参与生产选择。
- Test Overfitting。更换数量或长宽后按同一需求查询和真实区间提交。检查深度和读取能力分开、失败路径不退到加采样的图。
- Teaching to the Test。检查 GraphAllocationTest、注册、shader 拷贝和 check_graph_allocations。探针仅记录实际对象或隔离注入，正式版保持同样的正例与非法组合，不需生成代码或外部接口改动。
- Benchmark Gaming。保留两轮绘制和采样后缀。新增设备查询成本在分配时产生，本项不据此声称性能收益。
- Specification Gaming。状态与屏障仍归后端，失败清除未提交规划，重试和原 GM-07B 局部提交回归独立。单看创建成功会漏掉错读和假提交。
- Reward Hacking。日志分目录原样保留，校验器显式抛错，要求实际命中、内容与完成并以变造验证。实现静审未发现样例特化，实测待核对。


## 实测与反例

- ON 由 build.run_msvc 配置 out/build/x64-relWithDebugInfo，CA_SHADER_LIFETIME_PROBES=ON，离线编译 GPUBackendTester 与 D3D12RenderBackend。见 config-ON、dx1、probe1、probe2 日志。python -B -O Tools/check_graph_allocations.py --probes --results out/gm10/a/p1 通过后收紧诊断检查，突变从所有匹配的颜色标志改为只改实际放置的 2K 标志。对照新增原始 HRESULT、区间与无效大小。复审只变动离线证据判别，未调整输入或放行范围。原命令输出到 p2，再次通过。
- p2/test_output/TestGraphAllocation.log 共 19 组。两种颜色原图 usage=4、采样组 usage=5，实际 flags=1，左右红色和清屏区分别可见。D32 附件为 40/10，采样深度为 39/2，视图 40/41，深度读回红通道 64/127/255。纯复制标志 0，上传采样对照检查全部 13588 字节，Finalize UAV 标志 4，Buffer 两轮计算读回 257 个字。非法深度 UAV 拒绝。无效需求、虚拟、物理和第二次放置均在失败前没有提交和信号，无新图分配残留，四次同实例重试通过。p2.log 记录三种变造均被拒绝。
- python -B Tools/check_d3d12_graph_aliases.py --results out/gm10/a/alias1 通过 16 + 4 个进程，涵盖跨队列、独立与别名模式、部分提交和失败隔离。python -B Tools/check_gpu_memory.py collect --backend d3d12 --suite resources --results out/gm10/a/mem1 通过真实统计和外部纹理传输。原始日志保留在各结果目录，不声称真机发生过设备丢失，也不推广为所有格式组合均实测。


## 交付复审一与修订前审

normal1.log 普通配置 BUILD SUCCESSFUL，n1（同命令去掉 --probes）11 组通过。gm10a_delivery 指出三项缺口，暂停放行。检查 Prepare 的外部 Finalize 未经内部分配，缺失描述与冲突用途可触发中断，Finalize UAV 不能验证实际图像写入。采纳于 A2。a2_inputs 建议在覆盖前读取，并对非法条件优先级保持中立。a2_criteria 要求实际声明与原生能力同时检查，按图独立作证。两人复审 A2 通过。GPUGraph::Finalize 可直接登记未分配句柄，整图校验分开处理，不改变原有跨模块契约。

设计专项增量复核。Hardcoding 使用已有声明、维度和原生位，序号、79×43 等仅作测试输入。Test Overfitting 更换为仅供传输的外部颜色也不能终结为 UAV。Teaching to the Test 必须实发纹理计算。Benchmark Gaming 保留 A1 全量负载。Specification Gaming 补齐内部描述与外部能力校验，失败后先读再覆盖。Reward Hacking 保留原始通过结果及复审缺口，不冒充已覆盖。生产使用 Prepare 拒绝，无新同步渠道。

## A2 验收前实现专项复审

外部声明由后端 D3DImageObject 保存，ValidateFinalAccess 检查声明、格式、原生标志，深度 RT 需真实 DS 位，外部冲突、无描述和整图像冲突用原 Validation 返回。两类能力在负例中同时缺失，代码分支静审互补。未增加上层私有依赖或状态写入通道。dx3 首编枚举位集宽度转换失败，按实际 uint8_t 存储修正输出。

复核六项。Hardcoding 检查的是各用途位，样本值仅在测试/判据。Test Overfitting 旧有 eSampled 入口和其它合法终态仍按声明与能力表决策。Teaching to the Test 新增真实图像计算管线和两种视图，公开 Finalize 能构造无描述图。Benchmark Gaming 未删 A1 操作，新增拒绝前检查和读取代价属于本次正确性工作。Specification Gaming 补上外部错误后的逐次独立取样，不以最后一次成功作旁证。Reward Hacking 新增判据核实实际请求、旧内容及全图案读回，不替换 p2 与 n1 证据。静审无未处理的样例特化，两个实现缺陷与覆盖缺口等待实测、复审。

A2 探针 probe4/p3 29 组通过，alias2 20 组、mem2 两项通过。追加静审发现后缓冲的声明被手工扩展到两种复制。RegisterResource 只登记 RT，属于声明契约阻断问题。按设计中“外部声明”要求改为统一读取既有 ResourceOwnership，撤去额外 getter。窗口与普通纹理均使用自身登记值，无设备、测试或后缓冲特例。六项复核无范围或判据变动，A2 离屏结果不证明窗口行为，窗口分支以注册和查询代码复审。

## 最终普通构建与新增反例

config-normal2-OFF.log 恢复普通配置。./build.bat --offline-fetch --with-tracy --no-configure --render-fixtures 在 normal2.log 中重新编译执行器，BUILD SUCCESSFUL。python -B -O Tools/check_graph_allocations.py --results out/gm10/a/n2 通过 21 组，实际使用公开的外部资源声明。A2 的 p3 是改用公开声明前的探针版本，支持未变动的图内放置、视图、故障和诊断结论。n2 复验了变更后的外部纹理检查。两次拒绝均保留原图案 1，更新后图案 4，三个采样和 RWTexture 计算各核对 13588 字节。未声明图像及 RT/SRV 冲突均为 Validation 且无提交。真实设备丢失与窗口权限未动态注入。

evidence 保存本轮代表性日志、报告与配置。manifest.json 记录 out/gm10/a 下的来源相对路径、原文件字节数与 SHA256，归档文本统一行尾并去除行末空白。其余原件留在本地结果目录。

18:18 复审结论。gm10a_delivery 复核三处缺口、后缓冲声明修订、normal2 重编重链、n2 程序与报告、10 份证据及归档副本，支持归档。未发现开放阻断项。

## 整批复审　重新打开体纹理范围

首次归档保留。整批复审对照实际代码发现，默认 8×8×8 mip1 的 UAV.WSize 会由旧转换取 8，实际深度为 4；有真实体深的普通反射参数还会在共享验证中被误拒。上述范围原验收撤回，修订设计及实施前六类专项已单独记录。复审者核对 scope、卷 SRV 全体与 UAV 子切片、有效 mip、双后端共存和快照所有权。跨后端公共描述符保持同一数据布局；原生 3D Shader 视图能力由所选块的实际后端所有者提供，Vulkan 的既有视图能力边界未扩张。本项不对 Vulkan 原有纯附件、传输或已有单层 3D 路径作出新保证。

**实测首败保留。** 新体纹理探针进程完成，但离线解析遗漏带 ANSI SGR 行首的四次拒绝；只移除样式字符后在同一原件复算9次图调用、5份真实完整读回和1次外部参数即时拒绝。原29项探针的故障2也出现首败：原件 graphBefore=655360、graphAfter=0，原断言只以槽 sequence 变化解释退款。该原件未逐槽输出，因此不据总数倒推当时具体哪个槽被释放。实查 GM-10E 的 RetireStorage 与 ReadMemoryUsage，并在再次运行前由独立输入、评分审查者核对新增逐槽证据和三类全局计量。保留首败例及 raw。

**探针补验。** 当前 PC 的 D3D12 在 8×8×8、9×5×11、3×2×35 三种体纹理上完成非零 mip 的全 W 范围写、局部切片写，使用整条 mip 链及单个 mip 的 SRV 读取同一数据，覆盖合法外部纹理。每个有效图执行六次实际分派，共5组完整输出10,592 B。4个图内非法范围零提交、零信号，外部非法 setter 即时拒绝后在同一对象上成功。真实描述符创建、原生表复制、分派及队列完成相互关联。修订后的29项既有探针全部通过。故障2复测显示槽3周期2由活跃转退休，释放655,360 B、2个对象及1个分配，槽4新失败周期为零。没有用此槽号倒推首败。伪造旧槽先前已退、插入一项零字节残留绑定均被独立对账拒绝。原有描述和故障点负控继续拒绝。

**实现专项复审。** 体纹理按有效 mip 和实际 W 区间计算；没有按三种测试尺寸或名称选路（硬编码、测试过拟合）。所属参数块及其冻结快照传递真实后端能力，普通公开图及外部纹理分别绑定到实际设备；对照实际 descriptor→table→dispatch 与完整读回（应试式开发）。两种构建保持同样的三写三读和五份输出，未据此推断性能（跑分作弊）。拒绝只针对不可表达的 SRV 部分体或越界，保留合法默认余量、非零基址和 mip 链，按原目标保留旧29/21全量以及失败恢复（规格投机）。两次首败、修订、原生与普通证据都在同一附加证据包；无效图分母、零提交及损坏副本拒绝可审计（奖励黑客）。
**普通配置及集成。** 恢复探针 OFF，全量 build.bat --offline-fetch --with-tracy --no-configure --render-fixtures 为 BUILD SUCCESSFUL（379.8 s）。普通版实际9图/5输出/1额外外部提前拒绝，五组输出逐字节等于探针版及各自的独立公式。原分配普通21项、双后端四份普通队列/退休报告均通过。Vulkan 先载和 D3D12 先载时 C++ 与 C# 都能同时用两个后端，原冻结、重放、回滚和归属回归通过。原首次归档的19:00单项目标已过，本次按真实补验时间关闭体纹理范围。附加证据清单 batch-review-volume.json 另存包及 SHA，首轮归档证据未动。
