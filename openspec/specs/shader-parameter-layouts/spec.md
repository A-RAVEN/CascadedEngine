# shader-parameter-layouts Specification

## Purpose

面向代码生成的双目标着色器布局导出。为 ShaderLibraryCompiler 提供显式的离线 Slang 参数布局导出入口，保留每个目标的原始证据。用 Mesh3D 与覆盖数组、资源和非方阵的样例校验偏移、步长、诊断与重复生成。

## Requirements
### Requirement: 单个目标导出真实布局

离线工具 MUST 使用已链接程序的目标布局描述公开参数和结构化缓冲数据。

#### Scenario: 场景参数

- **WHEN** 对 SceneColor 分别生成两种目标
- **THEN** 两份文件都能定位 sceneParams 的 camera 和 objectData、元素结构、矩阵方向和 tint 偏移

#### Scenario: 数组与资源

- **WHEN** 反射包含固定数组、矩阵、纹理和采样器的程序
- **THEN** 区分值、资源与引用，保留顺序、元素步长和矩阵维数，明确不支持的类别

### Requirement: 反射产物隔离与诊断

工具 MUST 可重复生成，失败不发布半成品，正常库编译不依赖导出。

#### Scenario: 同输入重跑

- **WHEN** 输入与目标未变
- **THEN** 输出字节一致且不含工作站绝对路径

#### Scenario: 失败保护

- **WHEN** 源码编译或反射失败
- **THEN** 返回非零、报告着色器与原因，已有有效文件不变
