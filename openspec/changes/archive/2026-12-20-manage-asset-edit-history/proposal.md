## Why

资产调整需要可逆，脚本重新编译也不应丢失未保存值。旧回调和历史记录可能误改新文档或阻止旧程序集卸载。即使保存后切走再回来，也应能撤销上一笔操作，且不会替另一个文档写盘。

## What Changes

- 按文档组织撤销、重做、保存点和连续拖动。
- 在脚本候选激活前检查当前值和历史，成功后重建字段及预览，失败保持旧版本。
- 核对试玩隔离、存盘冲突和失败重试。

## Non-goals

不更改原有窗口命令 undo 语义，不提供跨进程历史、任意数据迁移或自动覆盖外部更改。

## Capabilities

### New Capabilities

- `asset-edit-history` — 资产编辑历史、保存点与脚本换代。

### Modified Capabilities

无。

## Impact

ASSET-04，依赖 ASSET-02、ASSET-03。涉及编辑文档、GameResourceReload、脚本版本管理和编辑器宿主测试。
