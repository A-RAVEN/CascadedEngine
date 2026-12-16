## Why

已生成的场景代码无法知道后加载的包或重新导入的着色器是否仍沿用原来的字节布局。只比较资源名和数量，会放过同名、同尺寸但矩阵或字段解释不同的数据。

## What Changes

- US1 在反射导出和库元数据中写入同源布局标识，阻止同一库合并不兼容的同名声明，保留旧版读取。
- US2 让 Mesh3D 在绘制前核对真实库中的布局，覆盖变体、缺失标识及同名漂移并评估槽位预解析。

## Non-goals

不新增设备运行中动态换库，不要求所有项目改用生成代码，不把目标相关物理槽号固定在 C# 里。

## Capabilities

### New Capabilities

- `shader-layout-compatibility` — 在实际库中验证生成参数与编译布局的兼容性，拒绝同名异构变体。

### Modified Capabilities

无。

## Impact

S4 计划在香港时间 04:25 前完成。涉及Slang、ShaderLibrary 导入和读写、CodeGen、Mesh3D、双后端验收和网页。
