## Why

**RA-11 · P1 · 统一反向解析并移出公开测试入口**（A18、B07）

公开反向解析只认一个接口，宿主和渲染接口还暴露了测试专用槽。修复已登记接口被拒和公开封装泄漏。

## What Changes

- 由注册表路由全部已登记的反向接口，保持代际、所有权及错误约定。
- **BREAKING** 移出 IScriptHost 和 CRenderBackend 的测试专用虚函数，同步迁移真实取表验证与重编译调用方。

## Non-goals

本项不涉及跨模块读取私有表、让夹具参与宿主路由或改变业务所有权。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `csharp-reverse-interface`：反向解析按登记路由并隔离测试入口。

- `csharp-resource-factory`：将指定测试虚函数改为宿主内真实取表，并保留原所有权和回调判据。

## Impact

涉及 IScriptHost、CSharpHost、生成注册表、CRenderBackend、D3D12 实现及 GPUBackendTester。绑定验收依赖 RA-08 的身份检查。原始证据与反例见本 change 的设计审查。
