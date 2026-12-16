# scene-visibility-preparation Specification

## Purpose

验证移动视口内的可见性准备、顺序与 GPU 结果。用 Mesh3D 场景加载和可控扩展覆盖六平面剔除、材质过滤、透明排序和连续帧。对照 ThreadManager 多种任务路径与托管作用域，在两种后端读回并分离准备和提交耗时。

## Requirements
### Requirement: 连续帧可见性

测试 MUST 使用场景几何在连续移动和材质筛选变化时保留可见项身份、同深度稳定顺序和绘制内容。

#### Scenario: 帧间可见集变化

- **WHEN** 相机穿越剔除边界或材质集合更换
- **THEN** 六平面剔除结果和顺序逐帧匹配独立标量参考

#### Scenario: 异常或取消

- **WHEN** 任意分片失败或取消
- **THEN** 不发布部分结果，后续准备仍可成功

### Requirement: 双后端实测

测试 MUST 在 Vulkan 和 D3D12 上对照原生及托管串行、并行准备的 GPU 输出和耗时。

#### Scenario: 实际绘制

- **WHEN** 分片按不同次序完成
- **THEN** 唯一所有者构图，逐帧读回匹配对应串行参考且反序对照能够揭示差异

#### Scenario: 重复计时

- **WHEN** 对照不同任务路径
- **THEN** 独立记录准备、汇合、合并、提交与总耗时，说明输入规模、参与线程及推论范围
