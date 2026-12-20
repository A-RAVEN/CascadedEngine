## 1. 构建计划

- [x] 1.1 [US1] 记录现有 ShaderLibraryCompiler 与原生导入的模块路径、两端固定库摘要及失败样例，确认现有 Editor、Presentation 构建入口。
- [x] 1.2 [US1] 增加 ShaderBuild 及构建接线，统一输入根、模块发现、排序、冲突检测与编译选项。
- [x] 1.3 [US1] 以公开编译契约调度 S14 结果，提供按目标装配的接口，验证纯编译不加载渲染后端。

## 2. 库装配与迁移

- [x] 2.1 [US2] [P] 迁移 Vulkan 装配，保留 SPIR-V 入口校验、绑定构造及发布字节。
- [x] 2.2 [US2] [P] 迁移 D3D12 装配，保留 DXIL、寄存器映射和现有库格式。
- [x] 2.3 [US2] 将两端 Produce、CompileShaderLibrary 和 CLI 接到同一计划，保持旧参数、宿主库输出与单目标离线入口。
- [x] 2.4 [US2] 以候选目录准备库和清单，加入失败撤销，覆盖错目标、声明冲突与第二个输出发布失败。

## 3. 兼容验证

- [x] 3.1 [US1] 比较同一输入经 CLI 与原生导入的模块列表、程序和布局，确认装配阶段实际编译次数为零。
- [x] 3.2 [US2] 双端运行 TestCSharpImporter、TestShaderLibraryMounts 与 Tools/check_shader_compatibility.py，核对历史库、固定摘要及失败后原件。

## 4. 编译验证与修复

- [x] 4.1 [US1] [US2] 运行 `build.bat`，若失败则分析并修复直到 BUILD SUCCESSFUL。
