## Why

当前 ShaderStruct 的单名称和单下标不能无歧义地定位嵌套数组、容器或混合成员。

## What Changes

- 在 RenderInterface 内提供普通数据、资源槽、子对象三种存储与统一校验。
- 由具体 CRenderBackend 实例按库、变体和使用位置建立参数对象，保留旧的按名访问。
- 类型擦除前保留值语义。外部资源在赋值时核对实例，图内名称在图解析后核对真实分配。

## Capabilities

### New Capabilities

- `shader-parameter-objects` — 为 ShaderStruct 建立按布局寻址的参数对象。

### Modified Capabilities

无。

## Impact

S7 · 为 ShaderStruct 建立按布局寻址的参数对象。依赖 S6。涉及 RenderInterface、ShaderLibrary 挂载、两端 ShaderStruct 适配。

## Non-goals

不公开 Device，不要求业务代码手算游标，不改变图提交职责。
