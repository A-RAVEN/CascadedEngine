# shader-target-layouts Specification

## Purpose

从 Slang 的链接反射中保留每个目标、容器和使用位置的值布局与绑定映射，使导出工具、库导入和挂载使用同一份可验证的描述。

## Requirements
### Requirement: 同一声明的多种布局

反射与导入 MUST 保留逻辑声明、按使用位置区分的物理布局以及真实绑定映射，普通数据大小与步长独立记录。

#### Scenario: 不同容器

- **WHEN** 同一 Tree 同时出现在 DXIL 的 StructuredBuffer 和 ConstantBuffer
- **THEN** 两者共享逻辑类型，分别保留 200 和 260 字节的内容大小、64 和 80 字节的 nodes 步长以及各自的矩阵间距

#### Scenario: 容器和子对象

- **WHEN** Boundary 中 Child 按值、常量缓冲和子参数块出现
- **THEN** 可分别还原父缓冲偏移、新缓冲原点、新空间及 cb 覆盖的三个描述符范围，两个目标不互借槽号

### Requirement: 发布与兼容

库和工具 MUST 用同一契约解释已链接程序，对真实冲突和无法验证的新记录给出带路径的诊断。

#### Scenario: 旧库与同名冲突

- **WHEN** 加载历史库或合并同一库中同一使用位置的矛盾声明
- **THEN** 按历史版本保留已有能力，缺新元数据的操作提示重导入，冲突不替换已有库和清单

#### Scenario: 相同输入

- **WHEN** 同一 SDK 对相同输入重复导出和导入
- **THEN** 描述内容稳定且不包含机器路径，布局导出和真实库的规范化记录一致
