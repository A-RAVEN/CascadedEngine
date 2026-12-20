## 1. 结果与输入

- [ ] 1.1 [US1] 用 Test/ShaderParameters/Typed、嵌套资源样例及既有反射反例固定两目标现有输出、入口与诊断，区分仅反射和库输入。
- [ ] 1.2 [US1] 在 Interface/ShaderCompiler 定义目标结果所有权、来源、所需投影和失败状态，复用现有反射及程序结构。
- [ ] 1.3 [US1] 将 Slang 链接后的布局、入口代码、元数据及参数投影归入同一编译流程，保留 SPIR-V 变换和逐入口校验。
- [ ] 1.4 [US1] 在实际目标编译处记录来源和次数，单独记录入口数，提供可由构建工具读取的诊断。

## 2. 兼容与验证

- [ ] 2.1 [US2] 将 Compile、CompileLayout、GetResults、GetTargetLayout 及 --reflect 适配到统一结果，保留旧调用方约定。
- [ ] 2.2 [US1] [P] 在现有编译测试增加多入口、任务归还后读取和连续成功、失败、成功的检查，核对每目标一次编译及旧结果不变。
- [ ] 2.3 [US2] [P] 运行 Tools/check_shader_layouts.py 和 Tools/check_shader_parameters.py，核对两种步长、旧投影及失败保护。
- [ ] 2.4 [US2] 用 GPUBackendTester 双端运行 TestNestedShaderBindings，核对 multi、mixed 像素，确保发布与验证使用同一程序。

## 3. 编译验证与修复

- [ ] 3.1 [US1] [US2] 运行 `build.bat`，若失败则分析并修复直到 BUILD SUCCESSFUL。
