## Why

MAT-07A。Vulkan 万对象测试在托管关停后以 0xC0000005 退出，宿主日志和 Windows 事件都指向参数快照终结器，内层测试却已写出通过报告。原生失效地址和触发顺序仍待确认。

## What Changes

- 定位录图快照从创建、共享重放到归还的完整路径，区分原参数对象、记录租约与已提交图的资源寿命。
- 由生成绑定和 CSharpHost 按所属会话管理快照，保证关停、重绑、脚本重载与迟到终结安全。
- 双后端验证共享重放与关停，同时检查测试报告和进程退出。

## Non-goals

不改变上传等待、句柄分配算法或参数布局。不将卸载竞态认定为已查明的唯一原因。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `graph-parameter-snapshots` 约束录制快照归还、共享重放及迟到终结。
- `csharp-host` 在关闭绑定入口和卸载原生模块前完成快照交接。

## Impact

涉及 Tools/CodeGen、生成的图记录、CSharpHost、Scripting.Managed 和 GPUBackendTester。优先于移除上传等待，以便单独识别关停回归。
