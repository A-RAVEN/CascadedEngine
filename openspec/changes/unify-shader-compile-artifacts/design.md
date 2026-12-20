## Context

S14 对应提案 US1 和 US2。ShaderCompilerSlang 的 DoCompile 在 link 后按目标读取 ProgramLayout。CompileLayout 会进入 getEntryPointCode 和 SPIR-V 变换与校验，但随后跳过元数据和程序保存。普通 Compile 又不导出工程清单所用的参数描述。GetTargetLayout 返回的引用只在 EndCompileTask 前有效。

## Goals / Non-Goals

让一次编译的多个消费者取得相同来源的、自有存储的结果。保留单目标反射、现有多目标编译和历史库读取。目录扫描、调度和磁盘缓存分别交给后续变更。

## Decisions

1. 在 Interface/ShaderCompiler 扩充目标结果契约，复用 ShaderCompileTargetResult、ShaderReflectionData、target_layout::Layout。按模块相对路径、变体输入、目标绑定程序与反射。结果以只读值或共享所有权交付，持有自有字节、字符串、布局和诊断。禁止保留 Slang 对象或编译器池借用地址。
2. 同一链接程序为每个请求目标取一次布局。逐入口保存最终字节、名字、阶段和元数据派生的绑定信息，SPIR-V 仍先 Lower 再 ValidateProgram。参数逻辑投影来自同一个 ProgramLayout，不能从统一的宿主结构倒推。保留同一类型在不同容器中的独立布局。
3. 分开表达目标编译失败、运行时反射不可用及参数投影不适用。旧工具能单独反射的输入继续可查，普通库中未要求 CodeGen 的模块不因旧参数投影限制而被拒绝。联合请求缺少任一必需结果时整批失败。不能通过空 JSON 或第二次编译掩盖错误。
4. 保留 Compile、CompileLayout、GetResults、GetTargetLayout 与 --reflect 的兼容入口，各自选择所需视图。依靠同一次请求的返回值复用结果。跨请求复用交给 S17。记录模块、变体、目标及实际进入目标编译的事件，多个入口分开记录，不以子进程数或耗时替代编译次数。

## Risks / Trade-offs

- 生成投影和运行时反射的支持范围不同 → 沿用已有正反样例逐项比对，按消费者诊断。
- 复用编译器后读取上一次的状态 → 成功结果脱离任务，失败清空当前结果，使用连续成功、失败、成功检查。

## Migration Plan

先固定现有反射和发布字节对照，再接入新结果并切换旧入口。回退只需恢复编译器和调用方，无需转换工程资产。
