## Why

项目需要在资产里引用纹理，在实体数据里引用材质。字符串无法表达目标类型，运行期句柄也不能写进文件。

## What Changes

- 提供可持久化的 AssetRef<T>，通过生成器为数据资产和场景组件读写类型化引用。
- 在 Inspector 支持按类型选择、清空和从资产浏览器拖入，检查源和导入结果。
- 提供显式解析接口，把已准备好的游戏数据资产交给 MAT-02，纹理继续走原资源通道。

## Non-goals

不在每次查询时加载文件，不向 ECS 引入资产依赖，不为纹理创建第二套所有权。资源移动追踪归 3D-08。

## Capabilities

### New Capabilities

- `typed-asset-references` — 持久引用、目标校验、选择器和拖放。

### Modified Capabilities

无。

## Impact

ASSET-03，依赖 ASSET-02、MAT-02。场景字段接入依赖 3D-02～04。涉及两类生成描述、资源导入映射、CEF 和 ImGui 输入交接。
