## Why

在单个材质不兼容但仍有其他有效绘制的帧，渲染器会输出视口诊断并继续提交。旧静默测试读取宿主上次抛出的异常，导致两端均把此前故意制造的网格索引错误当作当前问题。

## What Changes

- US1 核对当帧新增的视口诊断、对象名、着色器与缺失参数。
- US2 保留有效绘制、坏资源失败和后续空场景恢复的像素判据，复跑双端静默回归。

## Non-goals

不改生产错误通道，不清空历史记录或隐藏真实异常，不改其他测试失败语义。

## Capabilities

### New Capabilities

- `mesh-shader-failure-routing` — 验证 Mesh3D 单个材质缺少参数时报告正确对象并继续绘制其余实体。

### Modified Capabilities

无。

## Impact

S4d 计划在香港时间 07:57 前完成。涉及TestReferencedSceneMeshes 与手册。
