## Why

RenderGallery 已能用同一几何绘制两种表面，当前示例由绘制代码直接构造两份参数。需要一个可运行的工程例子，验证材质类型能直接参与 ECS 筛选，并且绘制阶段和 Shader 选择始终由工程决定。

## What Changes

- 基于 RenderGallery 的材质场景，新增可选的 ECS 示例路径。让两种同形项目资产的 AssetHandle<T> 直接充当组件，单独保留内联参数对照。
- 用只读查询生成工程自己的绘制列表，分别验证按类型筛选、按独立标记筛选和可选参数覆盖。
- 复用现有材质 Shader、强类型绑定、DrawCallBatch 和两端离屏读回。保留现有三个示例及检查。

## Non-goals

不引入统一 Material 基类、额外的材质 ID、专用生成器或 Material Runtime。不增加 GPUGraph 材质接口，不规定批次、上传或着色算法。不提前依赖场景格式、Inspector 或试玩 World 的实现变化。

## Capabilities

### New Capabilities

- `ecs-material-routing` — 可选工程如何以组件类型决定绘制集合，由工程解释参数。

### Modified Capabilities

无。

## Impact

MAT-03，依赖 MAT-01、MAT-02。涉及 RenderGallery 的工程示例、TestViewportGraphs 的测试侧和画廊离屏工具。ECS、资产层与 RenderInterface 不互相增加材质依赖。
