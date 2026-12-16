## Why

RunAsync 与 ParallelMapAsync 已能交付结果，普通 Task 完成无法指定随后脚本代码的执行位置。

## What Changes

- US1 提供可等待的主线程、后台和串行执行器切换入口，明确执行位置的有效范围。
- US2 用真实玩法、渲染脚本验证错误、取消、关闭与热重载，并给出完整使用示例。

## Non-goals

不让普通 await 自动保留线程亲和性，不授予场景或 GPU 写权限，不引入自定义通用 Task 类型。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `scoped-script-tasks` — 新增要求，通过 scene.Tasks 显式切换异步脚本下一段的执行位置。

## Impact

T4b，依赖 T4a。预计 45 分钟，包含复核、验证与归档。

Scripting.Managed 的 ScriptTaskScope 和 ScriptExecutor、游戏程序集、双后端脚本任务与编辑器验收。
