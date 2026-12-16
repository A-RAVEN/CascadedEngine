## Why

T6b 只有一个耗时显著的 PNG 分支，网格和材质过轻，无法判断多份同等体量的解码能否覆盖任务调度成本，也未区分进程内缓存命中。

## What Changes

- US1 以同一网格、四张同尺寸纹理和有序材质引用分别测量重新读取、部分命中和全部纹理命中。
- US2 原生与托管复用解码逻辑，核对交付内容、故障恢复和跨消费者寿命，保留配对样本。

## Non-goals

不改正式资产管理器、不强制清空系统缓存或声称磁盘冷启动，不上线全局缓存。

## Capabilities

### New Capabilities

- `multi-texture-loading` — 验证多张相近尺寸纹理的联合读取、缓存命中与发布。

### Modified Capabilities

无。

## Impact

T10 计划在香港时间 07:05 前完成。涉及AsyncMesh、ThreadManagedBench、T0 配对采样和网页。
