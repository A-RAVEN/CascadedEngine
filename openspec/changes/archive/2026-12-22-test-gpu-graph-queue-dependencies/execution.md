# GS-02 执行记录

2026-12-23 00:45（UTC+8），基线 c0347d7a，目标 04:00。

## 前审

gs2subject 从可见材料指出读者准备状态、两端槽数、见证独立性和聚合点误判，gs2criteria 指出同一消费队列的独立前缀、部分完成下的整槽保护、提交拦截与信号故障的区别。对照 D3D12 TrackExternalAccess、VulkanBuffer 的独占模式和 TestDeferredResourceUses 后将建议纳入设计末节。保留真实跨族交接与受控兼容读的区别，测试入口不进入公开契约。

两位初审者复核首轮修订，完善独立前缀与双点寿命输入后再次通过。s2a 编译问题修正后，s2b 实跑发现 Vulkan 直接读回 Compute 持有的旧见证被拒，另有第三图两槽满等待。gs2subjectrev 与 gs2criteria 对照真实记录和实现独立确认，若在竞争前补读回会掩盖同步缺陷，若直接放行任意 CPU 等待会漏报。设计末条固定修订边界。s2c 单独重跑 Vulkan 的两种阻塞、生命周期与连续写，四项通过。保留 s2b 原始异常日志。

## 复现

使用 x64-relWithDebugInfo，将 CA_SHADER_LIFETIME_PROBES 配置为 ON，在仓库根执行以下命令。输出目录必须是新目录，复核已采集目录时加 --offline。归档的 ZIP 解压到空目录即可离线复核。

```powershell
.\build.bat --offline-fetch --with-tracy --no-configure --render-fixtures
python -B Tools/check_gpu_queue_dependencies.py --results out/gs/queue-new
python -B Tools/check_gpu_queue_dependencies.py --results out/gs/queue-new --offline
```

这组矩阵要求两条实际队列。覆盖普通和显式延迟图。两端另用同一地址析构重建后端 Buffer 包装对象，通过生产 GraphAccess 接收 Direct 9、Compute 7、Direct 4，验证只读不互等、同队取最大点、写依赖汇合、代际隔离和初始状态。未更改硬件队列映射，未实测只有一条队列或无时间线的兼容硬件。

## 复审核查与修正

第一轮 s2d 的 34 个进程及离线复核通过，gs2delivery 发现脚本只辨先后可能漏掉错误作用域，信号失败后的真实排空和退休没有关联，生命周期等待标签大小写不符，Vulkan 跨族读者串行也不能证明同堆独立性。复核源码和原始记录后修正以下四处。

- 用真实命令判定 D3D12 X 覆写屏障，Vulkan 时间线等待、跨族 release/acquire 配对、阶段位和范围，连续写与复制也核对两端阶段。
- 提交故障检查真实已发出前缀、成功点、重试被隔离。D3D12 再核对完成查询和相同槽退休，缺失信号必须实际先双队排空。Vulkan 核对整次提交连带失败且失败图的内部存储保留至隔离重试之后。均为定点拦截，不能推论真实设备丢失的恢复能力。
- 旧对象门内检查 contextwait、slotwait、batchwait 和 drain。Vulkan 的独立推进取分批前缀的同堆 X/Z，D3D12 取双读者使用的同堆常量，外部 committed 资源没有可用堆区间。D3D12 前缀只有独立列表提交，图末统一发信号，不能声称单独查询了前缀完成。
- gs2subjectrev 和 gs2criteria 又独立核查同族回落与第五图满槽条件。Vulkan 在探针进程记录原生队列族、异步计算 pass 掩码、时间线与判定结果。仅替换路由的族输入，正常设备上仍执行真实命令。核对全部提交及发布只在 Direct，独立的无控制组继续保留。D3D12 原生计算队列无同族回落分支。

## 最终矩阵

s2e-build.log 记录 BUILD SUCCESSFUL。以 out/gs/s2e 运行上述两条 Python 命令，36 个独立进程和离线复核均通过。双端各 18 个，包含每端的原始三个回归、一个双入口退休测试。D3D12 再加 8 个竞争与连续写、6 个故障，Vulkan 再加 12 个竞争、连续写和同族回落、2 个整次拒绝。两次受控回落均观测原生族 0/2、有效计算族 -1、时间线可用、请求掩码 0/0/1/2/0。旧件 s2b 与 s2d 只供追溯，最终离线复核使用 [s2e.zip](evidence/s2e.zip) 与 [摘要](evidence/s2e.json)。归档保存启动配置、构建指纹、报告、测试日志和原始事件，不含标准流转储。

gs2delivery 最终复核确认先前两项 P1 和两项 P2 均已修正，三个二进制指纹一致，200 个归档条目与原件相符，支持归档。主审从空目录解压后再跑离线判定，36 项通过。
