## Why

**RA-08 · P1 · 用完整身份区分夹具、工厂和真实绑定**（A04、A05）

CodeGen 以短名和 Create 拼写判断例外，可能放过真实空实现或拒绝合法同名接口。先修正生成物检查，再推进 RA-09～11。

## What Changes

- 贯通声明来源、完整限定名、登记段和槽种类，保留既有编号。
- 只豁免具有明确合成来源的槽，校验正反向产物和真实调用。

## Non-goals

本项不涉及重排现有 ID、放宽反向检查或用新增名称白名单修补。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `csharp-bindings`：绑定身份与合成槽来源可追溯。

## Impact

涉及 Tools/CodeGen、interface-ids.lock、绑定清单与检查器。原始证据与反例见本 change 的设计审查。
