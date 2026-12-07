## Why

OBJ 导入器已经能产出 CAMH 网格，场景却只能绘制内联的三个顶点。让场景从磁盘恢复网格引用并画出模型，是下一步编辑器摆放真实资产的前提。

## What Changes

- 给 C# 的 MeshRenderer 增加持久网格资源路径，兼容已有内联三角形和版本 1 场景文件。
- 在正常场景渲染入口解析 CAMH，按索引和实体变换绘制多个三角形。缺失、类型不符或损坏的网格通过场景错误通道定位到实体和路径。
- 用真实 OBJ 导入产物在 Vulkan 与 D3D12 验证保存、重新加载与像素结果。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `csharp-scene` 扩展场景模型、场景格式、渲染期资源解析以及几何提交的既有要求。

## Impact

改动集中在 `Scripting/Managed/Scene/`、托管网格读取入口及 GPUBackendTester 的场景验收。沿用现有 CAMH v1 和位置/颜色顶点流。

## Non-goals

编辑器摆放、Inspector 和交互式保存由后续 change 承接。通用 ECS、父子变换、材质、资源热重载和新的 GPU 索引绘制接口均留给各自的需求。
