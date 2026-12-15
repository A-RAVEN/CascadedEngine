## Context

CRenderBackend::ExecuteGraph 返回 void。Vulkan 合并路径在返回前等围栏，D3D12 可在归还 CPU 租约后由下一次 Acquire 检查完成。vulkan-frame-manager 与 batch-vulkan-graphics-submissions 对同一默认路径有相反要求。审计基线为提交 123efc2，随原 H 保存在 openspec/changes/retire-viewport-graphs-on-completion/evidence/viewport-sync-audit.html。

## Goals / Non-Goals

US1 让内部调用者能判断一次调用实际提交了什么。US2 消除重复等待已复位围栏和等待未提交队列的风险。此阶段维持原有同步点和旧 C# 适配器的强引用及 WaitIdle 测试。

## Decisions

1. 保留公开 void 入口和既有 CodeGen 形状。增加宿主可用的内部结果通道，两个入口共享一次执行。结果跟随本次调用返回，避免全局 lastResult 被其他视口或嵌套调用覆盖。
2. 记录调用结局（空操作、校验拒绝、成功、部分提交、失败、设备丢失）、实际队列和每条队列的完成证据。记录与提交成功分开。没有完成证明时显式报告待完成或未知。呈现请求及其结果另记。只有可用成功输出才进入正常展示。
3. 普通 Vulkan 保持 G2 合并和混合队列现状。用可选的延迟回收语义承接异步要求，H0 不提供启用开关。D3D12 已发出信号时可以报告待完成。CPU 租约、围栏重置、Present 返回均不能代替完成证明。
4. 测试后端按指定提交序号暂停、放行或失败。覆盖工作已进入队列但后续 Signal 失败。无可靠信号时隔离资源，走可证明的排空或设备退出，禁止补造成功值。等待必须可超时诊断。

## Risks / Trade-offs

方法返回后再猜测执行结果会遗漏部分失败。在提交点记录每次成功，验证已知成功的前缀。D3D12 检查等待返回码与设备移除哨兵，Vulkan 区分超时与设备丢失。未知后端走保守路径。

## Migration Plan

先跑原生空图、传输、finalize 和旧脚本回归，再接入内部结果。验证关闭新调用方后行为与基线一致。
