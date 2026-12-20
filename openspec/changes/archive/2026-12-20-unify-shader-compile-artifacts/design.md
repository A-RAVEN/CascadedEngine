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

## 前审修订 r1 · 观测点与输入

- 在编译器实际调用 link、每目标 getLayout、逐入口 getEntryPointCode 的位置累计事件，按任务、模块、宏与目标识别。一次联合请求使用 Typed/Shaders/Test/Probe.slang 的 vert、frag，要求 1 次链接、各目标 1 次布局与 2 次取码。核对实际字节、名字、阶段、运行时绑定及既有保守使用掩码、步长 160/140、axes 112/104、pair 144/128 和两组投影。独立入口分别计数。
- 用测试专属目录中同一绝对路径，按 Probe、broken shader {、Typed 的顺序写入，最后一个改名 vert/frag 和 albedo 以区分新旧结果。每次任务结束归还并重借同一个池实例。失败后立即查诊断、空结果及无旧布局，前端失败允许零目标事件，报告请求集合。对保留的 A 再次逐项核对，旧 GetTargetLayout 借用期不变。
- 仅反射与库分别用 Probe、Typed、multi、mixed、无入口 Empty 和语法错误记录基线，合法与非法按入口分开。若 Empty 同时失败，不据此声称覆盖可选投影分歧。Buffer<float4> 涉及既有未知绑定断点，不作自动测试。另用 DXIL 和仅支持旧程序输出的 HLSL 请求联合参数投影，确认后一个目标不支持该投影时前一目标也未交付。只有观察到首目标已取码才计作晚失败。实际旧入口保留 HLSL 程序生成。
- 显式构建 ShaderSpirvProbe 及其接口代理，用 Tools/check_nested_resources.py、--invalid out/s12/raw/multi.spirv 逐入口比对发布与捕获字节并验证回滚，结合双端 TestNestedShaderBindings 验证绘制。对照时固定源路径及 SDK。新增测试使用真实独立测试宿主，公共接口不含测试逻辑。

HLSL 限制只针对新联合模式缺少逐位置目标布局。保留旧 CompileLayout 的参数 JSON 行为和原有 Compile 语义。

## 补充复核 r1.1

同一任务连续请求 SPIR-V、SPIR-V、DXIL，现有目标配置完全由目标枚举决定，重复选择视为同一目标。先联合编译 Probe 并核实两个不同目标和实际取码，再不结束任务调用单目标旧 CompileLayout，检查它明确拒绝，先前 GetResults 和布局不可再查，诊断指明单目标约束并且未链接。随后新 Parameters 双目标请求应得到两份独立投影且清除失败诊断。
