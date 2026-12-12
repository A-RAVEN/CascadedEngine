## Why

同类型引用可能指向别的实例，当前生成器会丢弃真实返回值。托管上传数组也可能在原生使用完成前解除固定。

## What Changes

- 只为可证明或明确声明返回当前实例的方法生成链式接口，保留其他有效签名和诊断。
- **BREAKING** 托管 byte[] 上传只允许复制，旧重载传 false 时在进入原生前报错。

## Non-goals

零拷贝所有者、重载槽位治理和渲染 API 迁移。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `csharp-bindings` — 收紧自返回识别和检测豁免。
- `csharp-native-render-binding` — 明确托管上传的存活期与拒绝行为。

## Impact

Tools/CodeGen、GPUGraph 的绑定声明、C# 上传调用及跨语言测试。可立即启动。
