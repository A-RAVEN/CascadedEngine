## Why

GM-06A · 分离 D3D12 逻辑 Buffer 与物理存储。D3DBufferObject 同时拥有逻辑描述、原生资源、访问历史和视图。先在一对一映射下分离职责，确保以后共享时所有路径都能正确寻址。

## What Changes

- 物理存储持有原生分配、末态和跨图访问历史。逻辑对象持有稳定范围、描述及视图。
- 统一验证上传、读回和绑定范围，保持每个持久对象单独分配。

## Non-goals

不启用池化，不修改图内别名分配及上层 C++、C# 接口，不调整队列依赖算法。

## Capabilities

### New Capabilities

- `d3d12-buffer-storage` 持久逻辑范围及物理存储的所有权和寻址。

### Modified Capabilities

无。

## Impact

前置为 GM-02A。D3D12RenderBackend 的持久资源、视图、执行器解析与读回。沿用现有资源所有权和执行槽保活机制。
