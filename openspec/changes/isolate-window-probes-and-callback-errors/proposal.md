## Why

**RA-10 · P1 · 隔离窗口自检并统一窗口绑定契约**（A17、B05、B06）

普通窗口 Tick 混入自检，窗口专用检查可能污染同名方法，回调异常交付也窄于主规范。普通 Tick 不驱动测试，生成器按声明施加约束。

## What Changes

- 把自检动作移到专用测试驱动，保留正常 UserScript 和事件泵。
- 为窗口索引检查声明归属，让待交付回调错误覆盖下一次主线程调用。

## Non-goals

本项不涉及取消窗口自检覆盖、改变脚本入口或让异常越过原生边界。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `csharp-window-runtime`：普通窗口生命周期隔离测试驱动。
- `csharp-bindings`：窗口索引约束和回调错误按声明生效。

## Impact

涉及 Scripting/Managed/Host.cs、窗口接口标注、CodeGen 与窗口测试。绑定验收依赖 RA-08 的身份检查。原始证据与反例见本 change 的设计审查。
