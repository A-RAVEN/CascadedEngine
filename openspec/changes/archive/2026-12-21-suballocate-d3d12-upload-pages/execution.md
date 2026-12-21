# MAT-07D 执行记录

基线 8058381d，原定 12 月 21 日 23:00，前序中断后顺延至 12 月 22 日 03:40（本机时间）。顺序在 GM-01 归档提交之后。

前审 d_subject 指出单目标连续写可能把目标偏移错当源偏移而侥幸通过，千笔记录不足以耗完 32 页，顺序读回不能证明在途安全。d_plan 指出旧校验器的整页假定、Debug 条件编译、完成与重置的区别以及计时归属。已对照分配器、调用者、测试构建开关、压测脚本与主规格，按设计末节修订。既有 TestGraphQueueGate 支持探针构建，退休信号注入当前只在 Debug，扩展到相同探针构建。额外失败只在独立测试进程触发。

两位复核均通过。门闩尽量用相互独立的队列点分开取证，并让选槽有机会回到被阻塞槽。公开统计只给占用汇总，区间正确性还需全字节与哨兵。

## 基线与所有权

- 普通缓冲由图执行器校验目标与图内数据范围，原来映射和复制固定从零开始。CBufferCopyInitialize 单独上传常量，纹理使用设备 footprint 和 UpdateSubresources，这两类继续独占整页。三条路径共用槽内 32 页上限。
- GPUFrameManager 从同步或延迟池取槽，IsIdle 检查双队列的退休围栏与未确认队列掩码。CPU 租约释放不等于重置。FrameContext::Aquire 在确认完成后才重置 FrameBoundResourceManager、释放临时资源并开启新周期。各槽保留常驻页至销毁。信号不完整时拒绝重借，按后端原有隔离和关停排空。映射只在 CPU 写入期间有效。
- 8058381d 原构建运行 python -B Tools/check_gpu_memory.py collect --backend d3d12 --suite uploads --results out/batch7/d-before-uploads。六档分别 31、32、32、32、32、32 页，0、0、1、32、68、968 临时请求。同槽复用，逐字节及库存校验成功。原始汇总见 d-before-uploads/summary.json，Mesh3D 基线接续同一构建执行。

## 实现

LinearMemoryManager 的 ReserveUpload 对已借出的 32 个页尾做有界查找。独占借用将页尾置为 65,536，普通缓冲按字节用剩余量判断，超页或确实无空间则临时创建。自上次退休后的首次借页区分新建与复用。StageBufferUpload 在校验后的区间写入，Map 指明无读，Unmap 精确给出写区间，失败不录入复制。GPUGraphExecutor 直接消费同一范围并保留原目标偏移。沿用原有错误传播和 FrameContext 的重置时机。不改公开接口及 Vulkan。

## 阻塞和故障证据

- 同构建目录开启 CA_SHADER_LIFETIME_PROBES，cmake --build out/build/x64-relWithDebugInfo --target GPUBackendTester -j 14。运行 python -B Tools/check_d3d12_upload_pages.py probes --results out/batch7/d-probes2，八个独立进程和内部报告通过。d-probes1 是初跑，增强 invalid 第二例的旧值区分和 signal 的退出见证后重建重跑。普通构建不导出故障入口。
- direct 和 compute 两侧各自阻塞时，另一物理点先完成，阻塞点保持 Pending。4 张独立压力图轮转其它 3 槽，原槽 4 的周期 3 和 131,072 B 临时存储未变。开闸后两点完成，普通与计算输出读回正确，周期 10 同槽复用 1 页，临时存储归还，previous 保留 3。真实后端的每一侧都单独验证。
- 定点模拟创建和映射调用失败，非真实耗尽显存。均在第一笔写已录入后命中，零长及目标偏移溢出也都返回 Failed/Recording 且无提交，原值及重试读回通过。信号故障为 Partial/Signal，submitted=1、signaled=0、状态 unknown，保留 131,072 B 临时存储，下一次 Rejected/Signal 且零提交。另两例 TestShaderPartial 同步及延迟都保留已发信号前缀，拒绝复用，正常关闭。

## 普通构建回归

- 还原 CA_SHADER_LIFETIME_PROBES=OFF，保持 CA_WITH_TRACY=ON。build.bat --offline-fetch --with-tracy --no-configure --render-fixtures 成功，见 out/batch7/d-normal.log。早期 d-try 已测扩展读回，复核发现关统计时少做复用写入。已统一开关输入，要求两个日志的完整读回数一致。
- python -B Tools/check_gpu_memory.py collect --results out/batch7/d-main-gpu，全新 28 进程通过，python -B Tools/test_gpu_memory.py out/batch7/d-main-gpu 各拒绝 34 个异常输入。原版整页基线可用 summary --policy whole 回验，新采集默认只认页内共享。扩展 TestGraphTransfers 开关各核 4,326,387 B。精确填满 32 页后额外 19 B 为一次临时分配，回到同槽时归还。单笔 65,537 B 单独临时分配，纹理和常量独占加普通数据 34 B 的混合阶段用 3 页。均保留原纹理、顶点读回。
- 独立纯上传从 31/32/32/32/32/32 页降至 1/1/1/1/1/2，六档新策略均无临时请求。千次的冷启动与同槽复用录制分别从 177.339/173.132 ms 降到 4.856/1.696 ms，重置从 0.008/94.030 ms 变为 0.003/0.447 ms。新建从 32 页减到 2 页，复用轮复用 2 页，临时物理量从 63,438,848 B 降到零。这些是单次执行观测。

普通版 out/batch7/real.py d-main-direct d3d12 独立进程分别验证 TestGraphTransfers、TestDeferredGraphTransfers、TestDeferredGraphQueues、TestOrdinaryGraphRetirement，宿主及各报告为 0。python -B Tools/check_frame_submission.py --backend d3d12 --output out/batch7/d-main-frames 五个回归通过，包括 TestComputeBuffer 的 105 次上传与跨队列依赖。额外复核五份内层 exit_code 均 0。

## 运动段对照

两阶段均用 python -B Tools/check_mesh_pressure.py --build-dir out/build/x64-relWithDebugInfo --backend d3d12 --objects 1000 --fine --results 加各自目录。前后分别为 out/batch7/d-before-mesh/run-6pafbsx8 和 d-main-mesh/run-rc_lpusg。python -B Tools/check_d3d12_upload_pages.py compare --before-uploads out/batch7/d-before-uploads --after-uploads out/batch7/d-main-gpu --before-mesh out/batch7/d-before-mesh/run-6pafbsx8 --after-mesh out/batch7/d-main-mesh/run-rc_lpusg --output out/batch7/d-main-comparison.json。原始报告和日志备份见 samples.zip，逐帧数据见 measurements.json。

四轮均 105 帧，提交结果、发布计数、绘制、关闭次序、内外退出及第 37 帧哈希 7346525848951370867 一致。取 23 至 36 帧运动段，按同一线程和实际上传区间分列中位数，单位 ms。

| 设置 | record | allocatorReset | 原生上传图 | Tick |
| --- | ---: | ---: | ---: | ---: |
| 等待，之前 | 187.435 | 119.923 | 317.794 | 468.900 |
| 等待，之后 | 6.970 | 0.020 | 20.089 | 193.345 |
| 无额外等待，之前 | 209.826 | 130.360 | 353.320 | 513.776 |
| 无额外等待，之后 | 6.765 | 0.018 | 19.386 | 183.226 |

Tick 含上传图，上传图含录制和重置，不能叠加。整帧仍慢，单机一次前后对照不能给出普遍提速保证。未推断万对象表现，也没有改变常驻小 Buffer 的放置策略。

d_post 对照 8058381d 及原始日志，复算四轮时序、核对压缩包 367 项和故障见证。未发现阻断项、验收降级或接口封装违规，支持归档。
