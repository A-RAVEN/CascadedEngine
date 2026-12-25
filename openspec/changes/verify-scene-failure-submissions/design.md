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
