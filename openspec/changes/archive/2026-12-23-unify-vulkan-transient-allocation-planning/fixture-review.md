# 批次复审补正 · 直接运行故障夹具

复审发现直接运行 TestVulkanPlacement 时，普通构建或没有设置 CASCADED_GS_TRACE=1 的探针构建可能把 create、commit、standalone 当作正常图成功。正式检查器原本已要求探针并核对真实路径。本项只修改测试入口，避免手动指定受控模式时误报。

## 场景与判据

复用本机 RelWithDebInfo GPUBackendTester Vulkan 离屏、统计开启、独立空目录、每个进程 180 秒及 32 MiB 限额。普通构建跑 normal（trace=0）和全部五个受控模式（trace=1）。探针构建跑 normal 与五个受控模式（trace=0），再用原 check_vulkan_placement.py 的六组完整路径和反例验证开启 trace 时行为。使用同一命令入口和 gpu_sync 的环境隔离、报告与日志机制。

normal 需退出 0，报告通过，保留两次正常图各四张全像素输出。五个受控模式在不具备注入条件时必须明确拒绝，退出 1，单项报告 fail 且 exit_code=1，错误包含 requires lifetime probes and CASCADED_GS_TRACE=1。不得出现图执行或像素见证。错误原因不同、超时、崩溃、报告缺失、验证错误都不能算通过。ON 且 trace=1 继续完整检查实际 route、前缀、读回与同实例恢复。完成后恢复普通构建。未增加后端开关或测试依赖。

v2d_subject 与 v2d_criteria 独立前审通过。采用已有启动器的进程隔离与限额，核对原生单项报告、进程退出及错误文本，检查所有日志的执行入口、读回标记与验证错误，保留完整正例。宏和环境必须同时具备，环境严格匹配单字符 1。范围限同次构建的测试器与模块。

## 复测结果

使用 --guard ON 时关闭逐条跟踪。正常图 2 次各 4 张全像素输出通过。create、commit、standalone、virtual、bind 均在首图前退出 1，单项报告与专用错误一致，未出现图执行和像素标记。随后开启真实跟踪，原六组验收与离线反例通过。未改后端实现。

恢复普通构建，03:17:13 vg-build 退出 0，BUILD SUCCESSFUL。--guard OFF 的 normal 无跟踪正常，另五组即使设置 trace=1 也均因缺少探针按预期拒绝。两组拒绝均没有执行图。fixture-review/evidence 内保留配置、可执行文件指纹、原始日志与目标报告，按 manifest.json 的 vg-ON_off、vg-p_off、vg-OFF_off 从空目录重放通过。此处仅能验证同次构建下的直接单项运行，实际注入仍须原六组的原生路径证据。

## 全批复审结论

v2_batch_acceptance 和 v2_batch_regression 独立核对 f35bcb9c 至 38761e77、原始工件与三项集成结果。前者复核 63 包 7,672 文件，24 条重放中 23 条成功，另 1 条如期拒绝错误峰值。后者检查登记、释放、同步、回退、接口封装和失败隔离，复放 B 新旧 GS-03、C/D 放置、最终队列、同布局对照、内存与读回。两人均未发现放行阻断。实现复审指出直接运行的取证局限，已按上方修订。两人分别复算新增 4 包 162 份文件及三条命令，均支持补正放行。未扩展到独立 GS-04 矩阵、交换链重建、强制专用分配、真实堆耗尽或跨版本混装。
