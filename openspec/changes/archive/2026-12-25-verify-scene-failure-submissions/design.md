## Context

**RA-07 · P0 · 统一场景错误语义并核验真实提交**

### A06 只有场景测试会把绘制错误重抛给 Tick（确认）

普通路径记录诊断并返回绘制失败。设置 CASCADED_SCENE_MESH_PHASE 或 CASCADED_CSHARP_SCENE_PROBE 后，缺失网格或错误着色器才额外抛异常，使测试能从 LastError 看到 Tick 抛异常。普通实现仍有日志。

原始依据及定位　Scripting/Managed/GameSession.cs 50–56、ProjectRendering.cs 345–359、Host.cs 649–655、Test/GPUBackendTester/Main.cpp 9039–9048、11469–11474

整改边界　基于普通路径验证诊断及失败行为，测试只观察，避免改变错误语义。撤回这两项对普通 Tick 的证明。

### A07 用成功绘制计数证明失败时没有提交（确认）

renderFrames 只统计成功绘制。若场景先提交再失败，计数仍可不涨。失败后宿主还会走清屏图的提交入口。当前判据没有区分两者。

原始依据及定位　openspec/specs/csharp-scene/spec.md 89–93、Scripting/Managed/Scene/SceneProbe.cs 166、ProjectRendering.cs 347–351、365–379、438–448、Test/GPUBackendTester/Main.cpp 9038、11490–11491

整改边界　分开记录场景图和清屏图的实际提交。这里确认的是证明不足，未证明损坏的场景图已经提交给 GPU。

## Goals / Non-Goals

- 让普通运行和探针共用错误路径，在实际提交处区分场景与清屏。
- 改用诊断、真实提交和恢复帧验证缺网格与错误着色器。
- 范围外包括强制普通 Tick 抛异常、禁止宿主正常清屏或更改场景格式。

## Decisions

GameSession 与 ProjectRendering 按普通生产语义报告无效资源并停止该场景绘制，Host 保留正常错误处理与清屏。场景探针只收集事件。

在既有提交边界关联帧、场景图和宿主清屏图，区分尝试、接受、失败。独立记录正常路径诊断。成功帧计数仅作辅助，不新增供测试调用的引擎公开接口。

## 面向测试用例编程专项审查

本次为设计阶段静态审查。上文记录原条件和发现，以下逐类核查拟议改法与可能误放行的反例。原审计所涉类别按发现分别追踪。A06 涉及应试式开发。A07 涉及应试式开发、奖励黑客。

- **Hardcoding（硬编码）**　不匹配特定网格路径、实体 ID 或环境变量改变异常。
- **Test Overfitting（测试过拟合）**　更换网格、错误类型、着色器及坏实体顺序，仍在场景提交前停止。
- **Teaching to the Test（应试式开发）**　对比探针启停的错误语义，普通运行也要能定位失败。
- **Benchmark Gaming（跑分作弊）**　清屏保留独立工作量，失败帧不参与成功绘制性能结论。
- **Specification Gaming（规格投机）**　保留网格实体、路径、原因及着色器定位要求，不新增 Tick 必抛要求。
- **Reward Hacking（奖励黑客）**　构造提交后才失败的记录作为检查器反例，清屏图不得充当场景图。

**结论**　恢复场景失败路径的验收依据。上述反例用于判别方案是否兑现原要求。本轮未执行实现验证，A06、A07 保持开放。实施前核对初版、现行契约和修订差异，若范围或判据变化须先复审。验收前另存本项实现专项审计，不能沿用设计结论。

## Risks / Trade-offs

异步或同帧多图会误关联。记录所属提交身份并用随后恢复的成功图确认采集实际工作。

## Migration Plan

同步迁移 Scripting/Managed、场景绘制管线与 GPUBackendTester。回退时成组恢复相容的产物和调用方，保留失败证据，并撤回受影响结论。

## 前审修订 v2

原始 P0 目标是消除按探针抛错和错误归因。csharp-scene 的网格失败发生在翻译阶段，顺序无关。shader-library-mounts、mesh-shader-failure-routing 则要求允许缺条目、缺 sceneParams 时仍画有效批次。细分初版“着色器路径错误”，禁止以局部诊断推断整图失败。保留原加载、生命周期、清屏、像素等所有判据，撤回旧探针异常与成功帧计数对普通失败和零提交的证明。

1. 保留 GameSession → Draw → Finish → Host。去掉按开关额外重抛。观察端由既有 SceneProbe 在同一宿主 Tick 的 Render 周围按需记录开始、结束、视口、帧、当前活动场景信息和成功计数。两个旧开关均关闭时夹具用独立输入命令经公开入口加载并注册同一场景。两组均可打开只读提交跟踪，不控制绘制、清屏、错误或 Tick。相同诊断按生产去重，成组替换输入或插入正常恢复，不重置缓存。
2. 视口输出（自动图、显式输出图、宿主清屏、呈现）由所有者区分角色。统一用公开 ExecuteGraphWithResult 走普通 deferred 路径，所有模式均按真实结果处理，成功须 Success / None / submissions>0。拒绝、未知、部分等不得记作绘制成功或重试，走现有失败报告路径。非视口通用 SubmitGraph 行为不变。调用前后记录序号、图 NativeSelf 和结果。另由 tester 在本线程通过现有 InstallGraphSubmissionProbe 独立记录每次真实图执行、身份、呈现、pass 和绘制信息，按次序一一核对。纯上传通过图结构独立列出，不能掩盖图提交。保留原生图与队列所有权，不新增公开测试接口。
3. 只对当前 Tick 新增区间取证，要求完整唯一开始结束、活动实体及帧号、图身份、顺序、结果，错误要有当帧 Game viewport 原因、准确资源（网格含 UUID），Tick 递增且 LastError 与此前一致，无新增 Tick 异常。失败时无场景图尝试或接受，离屏清屏一次，窗口清屏呈现和 staging 清屏分别一次。成功恢复要求场景图确实被接受，窗口另有呈现，当前输出图关联真实像素。接受不声称 GPU 已完成。无输出、跨帧、缺字段、重复、错图、额外图或结果不确定均判失败。

### 固定验收材料与反例 v2

- 本机 RelWithDebInfo，build.bat --offline-fetch --with-tracy --no-configure --render-fixtures。Tester 独立工作目录、双后端、--headless 1、逐进程报告与静默监视。TestCSharpScene 保留真实交换链，由 tester 通过窗口公开接口转发为隐藏无焦点创建。TestReferencedSceneMeshes 用 --suite quiet 离屏（也保留桌面分支，不做输入抢焦点实验）。先在保留旧重抛时见证新判据拒绝，后移除重抛复跑。
- TestCSharpScene 保留原 1–4 帧往返和注销断言，坏着色器场景从原文件加载，探针开、两开关关各一次，在同一会话恢复有效图并读回红心蓝底。TestReferencedSceneMeshes 保留原 create/close/open/cache 和缺文件、错类型、截断、坏索引、修复及相机序列。两组按相同资源与 UUID 经场景文件加载注册，加入不同路径的非首实体失败。按组检查 renderFrames 未因失败增长，修复后双实例各两面和背景逐点读回。混合缺条目与原 missingBlock 均须当前诊断、三个有效绘制及原像素。保留既有零尺寸和空场景检查。
- 同一判定器在真实记录副本上独立拒绝已提交后失败且计数未增、缺失（含全空或仅删场景）、重复、错帧、错图、旧诊断、Partial/Unknown、缺少清屏或清屏充当恢复。负例与真实证据分存。原始记录和失败日志留存，不能用只看最后一条或字段默认零通过。双后端真实运行、反例和构建结束后独立复审，无未解决问题方可归档。

## 交付复审修订 v3

原 2.3 和 v2 要求按实际提交结果处理，不重试。ra07_delivery 指出显式图 SubmitGraphCore 原先按 Submitted 拒绝同帧后续调用，v2 遇 Partial 或 Unknown 后该位未置，脚本尝试第二次输出可能重复执行。该回归阻断放行，原 accept 不足以覆盖它。按 project-render-pipelines 和 ViewportFrame.Live 的同步回调契约，在显式输出验证与物化后、首次实际进入原生执行前无条件记录本帧已尝试。该位不依赖结果或图对象，后续同帧显式输出均在原生之前拒绝。Submitted 仅表成功。非视口图可重复执行，验证前失败不消费尝试。不更改自动管线、清屏与呈现次数。

保留 v2 的实验，显式回归在原 TestProjectRenderPipelines --suite quiet 增加独立 retry 帧。真实 ViewportLifecycle 夹具提交一张白色输出图，随后尝试重交原图、换图再交，两者必须被拒并有本帧专属夹具记录，原生观察只允许一张工程图和一张宿主清屏，读回黑色且计数不涨，下一合法帧恢复。保留原 partial 抛错、skip 等所有用例。此回归证明公开入口同帧二次提交拒绝。对 Partial/Unknown 后的路径另以无条件置位顺序静态审计，保留判定器反例，不声称实际注入底层部分失败。另收紧坏着色器诊断原因，混合材质把当次图身份和帧计数绑定到像素来源。六项禁令不变，拒绝按 phase 或 status 特化生产重试行为，不能以读回黑色替代真实图调用数。
