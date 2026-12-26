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

## v2 初审修订（0db1d4bc）

原稿“或明确收窄”只描述旧审计备选，本项必须保留通用契约。修正 A18 的单接口覆盖缺口和 B07 的封装缺陷，不据此断言原业务失败或伪造。保留初版任务与原文，明确以下判据。

- 生成反向 Api_v2 时以静态类型信息标识方向，不占 ABI 槽。注册表为每个 host 类型编译出匹配该表类型的解析器，先检查当前宿主登记角色，正向表无解析器，不以 TargetTypeTable 推断方向。经原有取表函数检查版本、大小与 ResolveImpl 后再按所属表查 live、代际和接口标签。四列分片、编号、表大小和锁不变。不能把当前 6 个编号写进生产条件或按 fixture 数字排除；两域编号可重合。夹具登记仅用于独立产物检查，不进入宿主路由。
- 当前宿主 9/10/11/12/15/16 分别是工厂、资源、导入器、产出、ImGui UI 和 CEF 回调。解析只借用。主规范中所有权按创建路径解释，CreateImpl 由宿主强持有，CreateProxy 不接管注册表的资源所有权。错标签、零、旧代、代际复用、非反向（包括正向目标表）、未知与未登记都拒绝，核对当次 LastError 的编号或句柄和原因。沿用 RA-10 的原生既有诊断，成功不清除其他来源错误。明确区分解析空指针和释放 1001。CEF 持有人主动释放，不认为清空面板即释放句柄。
- 由 CSharpHost/tests 提供隔离驱动契约，只在测试工程为宿主启用编译。tester 在 LinkModules 前向模块管理器借挂驱动，宿主成功 Boot 后按需连接，并在 Shutdown 前断开。调用宿主编译的适配器，经已交给托管侧的同一份 m_api.get_interface_api 探长、取表，按宿主身份、可用性、表大小和版本校验。无测试客户端则不提供取表路径。不新增生产虚槽、动态符号导出、强转、friend 或私有实现依赖。不重填 EngineApi，不回落 EXE 单例。
- 移除 IScriptHost 测试虚槽与宿主覆写、CRenderBackend 空钩/跳过声明、D3D12 声明与实现。迁移 Main.cpp 原 2649、9232/9239、10331/10340 和 WindowLifecycleTest.inc 原 77，公共取表辅助还覆盖 3、13 等正向表。保留资产 13 实例与登记一致、未知 ID 真实报错、原有两阶段检查、代际、替换、释放和回调判据。同步修正测试文档，保留历史审计记录。重编双方和两后端。
- 用同一真实宿主上同时存活的 C# 工厂及 C# CEF 回调核对表和公开借用地址相等、委托与参数读数、工厂产物字节、无串扰。覆盖六个反向类别（已有托管探针或实际表创建带可观察回调），10 验借用，注册替换后旧两路失效、保活归零，新工厂可用。资源句柄清除后旧两路失效，注册表对象仍存在，释放后计数归零。原异常、错线程与重复释放保护不变。拒绝样本避免遗留错误假绿。CEF 回调对象不依赖浏览器或登录。
- 双后端分进程执行 TestScriptHost、TestWindowLifecycle、TestCSharpWindow、TestWindowSharedHost、TestCSharpWindowCallbacks、TestCSharpResourceFactory、TestCSharpImporter、TestCSharpAssets、TestReverseVoidCallback 及新增的路由覆盖。用 CoreTests、RA-08 身份检查、登记产物和 ABI 检查、build.bat 核实。保留原始失败和当前产物。

v2.1 落实当次诊断。夹具在每次公开拒绝前经同一宿主真实未知编号取表置入可区分错误，再核对完整诊断；成功借用验证不改变前一错误。见 execution.md。
