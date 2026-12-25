## Context

**RA-09 · P1 · 值类工厂与图重放共用显式通道**

### A03 值类生成依赖构造声明顺序（条件反例）

值类工厂须与构造通道一一对应。生成器按访问顺序收集构造函数，再按固定的 Object、External、Backbuffer 顺序配号。仅对调 ImageHandle 的纹理和窗口构造声明，工厂就会交换 1 与 2，图重放仍按旧含义解码。当前头文件顺序恰好匹配。

原始依据及定位　CACore/header/CodeGenMeta.h 217–222、Tools/CodeGen/CodeGenMain.cpp 4509、4532–4575、4630、Interface/RenderInterface/header/ShaderResourceHandle.h 52–93、GraphRecord.cs.in 568、graph_records.py 18、43–49、335

整改边界　显式描述通道与枚举的对应关系，生成与重放共用。用调序和等价命名举反例。没有证据表明现有头文件已经生成错号。

## Goals / Non-Goals

- 显式建立构造、通道、枚举值和载荷的唯一关系。
- 让 C# 工厂、图记录和原生重放消费同一份映射，保持既有编码。
- 范围外包括公开原生私有布局、按参数名字猜通道或允许手填偏移。

## Decisions

以 CA_BIND_VALUE 语义建立显式构造签名、通道、稳定枚举值及载荷描述。生成期拒绝歧义、冲突与缺失，禁止按遍历序或参数拼写推断。

CodeGenMain、graph_records.py、GraphRecord.cs.in 与原生解码使用同源映射。对已有 Object、External、Backbuffer 的线上数值和载荷语义建立兼容对照，禁止按新顺序重编号。

## 面向测试用例编程专项审查

本次为设计阶段静态审查。上文记录原条件和发现，以下逐类核查拟议改法与可能误放行的反例。原审计所涉类别按发现分别追踪。A03 涉及硬编码、测试过拟合。

- **Hardcoding（硬编码）**　通道语义由声明决定，枚举稳定值有兼容依据。
- **Test Overfitting（测试过拟合）**　重排构造、改参数名、引入合法同形不同通道时结果保持一致。
- **Teaching to the Test（应试式开发）**　用实际生成工厂与图重放验证目标对象，不能只比模板文本。
- **Benchmark Gaming（跑分作弊）**　同一批图记录完整重放，无性能豁免。
- **Specification Gaming（规格投机）**　保留值类和所有既有工厂，不能删除冲突通道规避。
- **Reward Hacking（奖励黑客）**　用独立旧记录抓住生成端和解码端同时换号的假通过。

**结论**　消除声明调序引起的静默错解码。上述反例用于判别方案是否兑现原要求。本轮未执行实现验证，A03 保持开放。实施前核对初版、现行契约和修订差异，若范围或判据变化须先复审。验收前另存本项实现专项审计，不能沿用设计结论。

## Risks / Trade-offs

生成与解码一起出错也可能往返成功。保留旧编码的独立语义参照，并经真实图执行核对资源身份。

## Migration Plan

同步迁移 CACore 标注、Tools/CodeGen、ShaderResourceHandle 与图记录生成器。以 RA-08 的完整身份检查复核产物。回退时成组恢复相容的产物和调用方，保留失败证据，并撤回受影响结论。
