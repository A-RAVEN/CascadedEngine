## Why

开发者需要直接操作相机、材质数组和资源字段。当前 C# 生成器只处理单项资源，C++ 也缺少同源的参数接口。

## What Changes

- 项目默认生成 C#，按清单可增加 C++ 输出。两种语言使用同一声明模型，支持自然的嵌套字段、定长下标和强类型资源赋值。
- 利用已有模块实例和 ShaderStruct、SetParam 契约接入，保留动态反射路径。

## Capabilities

### New Capabilities

- `typed-shader-objects` — 生成 C++ 和 C# 的强类型参数接口。

### Modified Capabilities

无。

## Impact

S10 · 生成 C++ 和 C# 的强类型参数接口。依赖 S7、S9。涉及 Tools/CodeGen、项目 ShaderParameters.json、RenderInterface 公开绑定、原生和托管样例。

## Non-goals

不移除旧入口，不让 C++ 依赖 CLR，不在这一项宣称支持跨布局批量上传。
