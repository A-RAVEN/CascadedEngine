## Why

GS-03 · 图内物理别名交接回归。GM-07B 的多前驱、分段覆盖和多读者主要在生产函数上受控验证。真实提交中漏掉一次交接，最终图像仍可能碰巧正确。

## What Changes

- US1 覆盖双后端实际临时资源绑定与交接，补齐多前驱汇合、部分覆盖、分裂后重合和连续多代复用。
- US2 核对前驱最后使用到后继第一次实际访问的完整顺序，包括常量初始化、复制、拆分屏障边界与附件初始化。
- US3 以不复用或独立存储对照检查结果与多余等待，明确不重叠、同时存活和安全回退。

## Non-goals

不强制不同后端采用同一放置算法、屏障种类或队列拓扑。不改生产分配策略，不提前实现 GM-02B 或 GM-06 的持久子分配。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `gpu-sync-testing` 增补物理区间、真实交接及边界回归。

## Impact

依赖 GS-02 和已完成的 GM-07A/B。复用 TestGraphAlias、check_d3d12_graph_aliases、Vulkan 图内别名与资源统计夹具，保留 GM-02A 的原始场景和 GM-02B 前后可比性。
