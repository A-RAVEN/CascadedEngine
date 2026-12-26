## Why

**RA-13 · P2 · 校正 CEF 独立探针的样本和帧对应关系**（A08、A09）

独立 CEF 探针可排除首帧错误，相邻读回条码也无法证明逐帧与页面一致。限独立探针，旧逐帧结论暂停采信。

## What Changes

- 用独立的页面阶段界定测量窗口，保留全部回调及错误。
- 让页面发布、回调、读回建立可核验对应关系，独立统计正确率和耗时。

## Non-goals

本项不涉及更改编辑器 CEF 接入、把探针现象外推到编辑器或调整原性能阈值。

## Capabilities

### New Capabilities

无。

### Modified Capabilities

- `cef-osr-spike`：加速探针逐回调核对并保留分母。

## Impact

涉及 Test/CefOsrSpike 的本地页面、frame_consumer、main 和报告。原始证据与反例见本 change 的设计审查。
