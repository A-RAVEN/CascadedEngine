## Context

**RA-11 · P1 · 统一反向解析并移出公开测试入口**

### A18 通用反向解析器只支持一个 CEF 接口（待核）

公开方法按接口编号和句柄解析。已登记的有效 IResourceFactory 句柄走公开方法会被拒，但同一宿主可通过生成表解析。已确认接口覆盖缺口，缺少按测试身份特判的证据。

原始依据及定位　Interface/ScriptHost/header/ScriptHost/IScriptHost.h 34–40、CSharpHost/private/CSharpHost.cpp 160–176、668–695

整改边界　让公开解析入口按实际注册表处理，或明确收窄接口契约。当前资源工厂业务另走表，不能断言该业务已失败。

### B07 公开接口含测试专用入口（确认）

RunTestCode 是空钩子，GetInterfaceApiForTest 直接转发到真实注册表。属于封装问题，不足以认定结果伪造。

原始依据及定位　Interface/RenderInterface/header/CRenderBackend.h 173、Interface/ScriptHost/header/ScriptHost/IScriptHost.h 42–48

## Goals / Non-Goals

- 由注册表路由全部已登记的反向接口，保持代际、所有权及错误约定。
- 移出 IScriptHost 和 CRenderBackend 的测试专用虚函数，同步迁移真实取表验证与重编译调用方。
- 范围外包括跨模块读取私有表、让夹具参与宿主路由或改变业务所有权。

## Decisions

由生成注册表按接口 ID 找反向路由，在所属表校验句柄、代际与存活状态。保持 LastError、线程和保活语义，解析不隐式接管所有权。前向、未知和夹具类别不进入反向路由。

移除 RunTestCode 和 GetInterfaceApiForTest，迁移所有调用。真实取表测试经宿主所有者内的测试驱动调用实际 EngineApi 入口，跨模块客户端只依赖正式契约。同步构建虚表双方，禁止新设等价公开测试钩子。

### 现行规范迁移

csharp-resource-factory 原文要求 tester 经 GetInterfaceApiForTest(9/10) 取宿主表。该名称约束与移出测试专用虚函数冲突。本次同步修改这一处取表途径，保留接口编号、实际 EngineApi 路径、两段取表和创建模块唯一所有权。旧 tester 其他依赖点也逐个迁移，包括未知 ID、资产和 keepalive，禁止回退到 EXE 自有表。

## 面向测试用例编程专项审查

本次为设计阶段静态审查。上文记录原条件和发现，以下逐类核查拟议改法与可能误放行的反例。原审计所涉类别按发现分别追踪。A18 涉及硬编码、测试过拟合。

- **Hardcoding（硬编码）**　去掉单个 CEF 接口的硬分支，按登记元数据分派。
- **Test Overfitting（测试过拟合）**　同一宿主内覆盖资源工厂、CEF、替换、释放、旧代与未知编号。
- **Teaching to the Test（应试式开发）**　真实注册、解析、调用与失败取表都要经过生产路径。
- **Benchmark Gaming（跑分作弊）**　无性能承诺，不能删除困难的反向行为用例以缩短流程。
- **Specification Gaming（规格投机）**　保留通用解析契约、原取表错误与资产测试，禁止缩成单接口。
- **Reward Hacking（奖励黑客）**　核实返回对象及回调效果，不能以非空地址或转发桩存在判通过。

**结论**　修复已登记接口被拒和公开封装泄漏。上述反例用于判别方案是否兑现原要求。本轮未执行实现验证，A18、B07 保持开放。实施前核对初版、现行契约和修订差异，若范围或判据变化须先复审。验收前另存本项实现专项审计，不能沿用设计结论。

## Risks / Trade-offs

句柄数字可跨表重复，不能脱离接口 ID 判断。复核资源工厂的所有权转移与 CEF 借用，防止重复释放。

## Migration Plan

同步迁移 IScriptHost、CSharpHost、生成注册表、CRenderBackend、D3D12 实现及 GPUBackendTester。以 RA-08 的完整身份检查复核产物。回退时成组恢复相容的产物和调用方，保留失败证据，并撤回受影响结论。
