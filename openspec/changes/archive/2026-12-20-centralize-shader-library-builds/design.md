## Context

S15 依赖 S14。Vulkan 和 D3D12 的 ShaderImporter::Produce 各自遍历目录、配置编译器、合并声明并写库。ShaderLibraryCompiler 目前从后端动态库解析 CompileShaderLibrary。CMake 以该命令为 Editor 和 Presentation 构建宿主库。资源导入还有独立的原生入口。

## Goals / Non-Goals

US1 统一收集模块和编译调度。US2 保持两端运行时产物、离线构建和编辑器导入行为。此步不改变运行时渲染 API，不要求所有项目安装或启用两个后端。

## Decisions

1. 新增独立的 ShaderBuild 构建模块。输入包含内容根、库名、目标集合、模块选择、搜索路径和编译设置。以根内规范相对路径标识模块，排序固定，区分变体和目标。保留原目录发现、入口路径、空目录及诊断语义。不同内容根下的同名模块须隔离。
2. ShaderBuild 依赖公开编译契约，调用方提供编译器和目标库装配能力。后端实现专用装配，接收同一目标的只读 S14 结果，负责构造描述符或寄存器映射、去重、入口校验和 shLib 序列化。公共层只协调请求、校验来源和交付，不引用后端私有头文件。后端装配不能回调自身的导入入口再次编译。
3. 沿用 ShaderLibraryArtifact 的声明合并、版本、摘要和挂载校验。每个库先在独立候选目录生成文件及配套清单，通过校验后才发布。库集合由请求声明，后续目标失败须撤销整组候选，保留上次成功输出。单端请求只构建一个库。
4. 将原生 Produce 及旧命令转为同一流程的适配器。允许离线按需加载库装配实现，禁止创建图形设备。纯编译请求完全不加载后端。保留现有目标文件路径和 CMake 依赖，运行时继续独立读库。

## Risks / Trade-offs

- DLL 与调用者的对象寿命不同 → 产物数据归公共契约所有，装配器在所属模块卸载前销毁。
- 改变遍历顺序导致库摘要漂移 → 先保留原发布基准，逐项检查程序和声明，不能直接刷新 golden。

## Migration Plan

先接入公共请求与装配接口，逐端迁移，再收拢 CLI 和资源导入。回退时还原适配器和构建接线，保留旧库及清单。

## 前审修订 r1

- 基线 bf0ff82。固定同一 PC、SDK、源绝对路径和编译配置。先记录旧命令及原生完整库，双端各自比较 15 模块、入口与布局、清单和整个库的固定摘要，独立输出并以实际编译记录排除陈旧文件。保留 --reflect 和原生 CompileShaderLibrary。Editor 的 Imgui、ViewportCopy 及 Presentation 的 ViewportCopy 由四个独立 CMake 命令生成，核实四套实际内容。
- 用独立 ShaderBuildProbe 对同一根显式正逆序，按路径组件忽略大小写排序以保持现有目录顺序。拒绝同库同目标重复规范模块及根外输入。两个不同根同相对名不同内容分别构建，不按入口名跨模块去重。无 .slang 时原生返回无产出无错误，旧命令返回非零且保留原件。全无入口、有效与无入口混合分别以旧命令实测为准，保留编译诊断或跳过行为。显式请求投影须提供有效入口。
- 独立进程核查纯编译不加载两端，单目标只加载所选 DLL。用实际 GetCompileTrace 在 EndCompileTask 前记录模块、有效宏、目标、布局和入口次数。临时源移开后以已结束的编译结果装配，装配入口不持编译器。验证来源路径、宏、result.targetType 与 layout.target，程序与布局入口一一对应。用错目标、错布局、错来源/变体、遗漏及等数量重复入口分别证明拒绝，保留真实 SPIR-V 错码检查。
- 装配器在后端内完成声明合并、构造与 Publish，保留先序列化再 PrepareBindings 及读回验证。原生 IPublishedResource 交回资源管线，离线只调用公开装配能力。ShaderBuild 只使用公开编译契约和通用文件交付，清单按公开 ShaderManifestPath 定位。候选按请求隔离并清理库和旁路清单，注意 CMake 可并行写不同目标。对象在 DLL 卸载前销毁。
- 用真实双端 A 和内容不同的 B。先有成功候选后让后端拒绝错误目标或入口，再以允许读取但拒绝重命名的 Windows 句柄锁住第二端最终清单，检查具体失败路径与已安装顺序。检查四件逐字节仍为 A，初始缺失的首端无残留，解锁重试四件均匹配 B。要求返回后的整组完整性。用 check_shader_compatibility.py 核对声明冲突保护和合法矩阵布局差别，用 check_nested_resources.py 核对 SPIR-V。TestShaderLibraryMounts 指定 CASCADED_LAYOUT_FIXTURES，检查两端真实 MeshV1/V2/V3 输出。保留 TestCSharpImporter 固定摘要，不刷新锚。
