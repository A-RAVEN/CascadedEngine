
# S14 执行记录

基线 5db14d9，2026-12-20 13:47 UTC+8 开始。S14 目标 15:00、S15 16:45、S16 18:15、S17 20:00、S18 23:30，整批复审预留至次日 00:00。逐项审查、实施、复审、归档和本地提交。当前 PC，x64-relWithDebugInfo，已有编译器、SDK 与两后端。工件已推送，保留其他 3D 工作。

前审 A 指出相同入口名、不同路径和图像无法单独证明编译次数、来源与保活。B 要求区分早晚失败、运行时反射与投影边界，并核对真实库字节。已在设计 r1 采纳。检查到 CollectResourceUsage 仍保守标记所有入口，保持兼容。测试不在通用接口中插入人为失败。

r1 前审双方复核通过，HLSL 限制明确为联合模式必要的逐位置布局，维持旧 API。

改动前使用 python out/s14/check.py before。out/s14/before 含同一目录两端 Probe、Typed、multi、mixed 的反射与库共 16 个成功产物、无入口 Empty 与 broken 共 8 次非零退出。两类反例在两个入口均失败，不能用于证明可选投影分歧。

在 Compiler.h 以独立封装保留现有序列化类型。Compiler_Impl 在实际 link、取布局、逐入口取码处记录调用，任务内暂存结果至全部成功。独立反射沿用参数投影，库沿用运行时反射，联合模式两者都请求。同步了 ShaderSpirvProbe 的编译契约代理。

logs/ninja-r1.log 与 ninja-probe.log 显式构建 ShaderSpirvProbe、ShaderLibraryCompiler、两端和 ShaderArtifactProbe。ShaderArtifactProbe Test/ShaderParameters/Typed out/s14/probe-r1 成功，logs/probe-r1.log 显示同一个编译器依次取得 A、错误、改入口与字段的 C。联合请求 1 次链接，每目标各 1 次布局和 2 次取码，保留的 A 完整比对不变。晚失败时 DXIL 两入口已取码，HLSL 缺目标布局且未交付任何结果，旧 HLSL Compile 和 CompileLayout 分别成功。python out/s14/check.py after 逐文件核对之前 24 项的返回码和实际摘要，全部相符。另用 Tools/check_nested_resources.py --bin out/build/x64-relWithDebugInfo/bin --results out/s14/nested-r1 --invalid out/s12/raw/multi.spirv 验证捕获、发布、SPIR-V 校验与回滚，见 logs/nested-r1.log。独立投影和库一成一败的合法输入没有动态证明，已核对按请求模式执行的分支。

用 out/s6/command.cmd 提供 MSVC 环境，执行 python -B Tools/check_shader_layouts.py 和 check_shader_parameters.py，均传 --bin out/build/x64-relWithDebugInfo/bin。logs/shader_layouts-r1.log、shader_parameters-r1.log 均通过，保留目标差异、顶层 ConstantBuffer 及旧投影。

build.bat --with-tracy --offline-fetch --no-configure 成功，见 out/s14/logs/build-r1.log。python out/s12/regress.py 14 r1 TestNestedShaderBindings TestCSharpImporter 两端各一组，共 4 份独立报告通过，见 logs/results-r1.json 和对应 detail 日志。绑定产物基线 0/0/0。

复审发现同任务 CompileLayout 前置异常留下旧结果，重复 SetTarget 可能多次编译，已有布局借用可能提前失效。r1.1 经 A、B 补审后加入同任务失败和恢复路径。按目标去重，统一重置请求状态并保留已借用批次至任务结束。

修订后以同样命令复跑，见 logs/ninja-probe2.log、probe-r2.log（重复选择、拒绝后不可查询、已借用数据仍有效、双目标重试）、after2.log（24/24）、nested-r2.log、shader_layouts-r2.log、shader_parameters-r2.log、build-r2.log、results-r2.json（4/4）。均成功。

交付复审在修订后支持归档。独立复算 16 份有效摘要、8 次失败无产物与 12 个实际捕获，核对修复及双端日志。联合生产装配与生成依次由 S15、S16 接入。
