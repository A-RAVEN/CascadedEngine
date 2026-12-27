## Why

场景保存 float3 欧拉角，Mesh3D 用 System.Numerics 组合矩阵，Jolt 输出四元数。拾取、物理写回和角色相机都要在这些表示之间传值，需要一组能暴露轴序、单位和转置错误的独立样本。

## What Changes

- 记录现有 3D 示例的空间约定，提供可复用的 C# 变换与位姿转换入口。
- 用 CPU 用例核对模型、相机和投影，用现有 Mesh3D 与可选 Jolt 验证边界。

## Non-goals

不重写数学库，不改 GPUGraph、着色器布局、场景文件或 Jolt ABI，不要求其他工程采用 3D 坐标系。

## Capabilities

### New Capabilities

- `scene-math-3d` — 可选 3D 数学约定与跨表示验证。

### Modified Capabilities

无。

## Impact

3D-01。涉及 Samples/Mesh3D、Test/Fixtures/MeshRenderGame、可选物理测试和 C# 数学代码。可独立于图形接口改动验证。
