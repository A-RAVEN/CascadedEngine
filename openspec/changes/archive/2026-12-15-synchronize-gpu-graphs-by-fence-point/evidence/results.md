# H2 跨图依赖与回收验证

2026-12-15，基线 a788d7c。按 `./build.bat --config Debug --render-fixtures` 及 `./build.bat --config RelWithDebInfo --render-fixtures` 构建。使用各自 bin 下的 GPUBackendTester，逐项执行 `--backend <vulkan 或 d3d12> --test <用例名> --headless 1 --report <绝对路径>`，每个进程最多 120 秒。JSON 中按构建保存了二进制摘要、实测结果和提交日志。h2-first 与 h2-debug 属于中间回归，h2-verify 包含追加的并发和局部更新检查，h2-rel 为优化构建回归。

- Debug 设置 VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT，检查测试与图形诊断日志。TestDeferredGraphTransfers 的 12 组上传、采样均延迟回收。Vulkan 与 D3D12 分别观察到 17 和 4 次未完成查询。连续改写 CPU 输入后，12 张图的像素均正确。排空后弱引用失效。另用两个句柄局部覆盖一个缓冲，两个线程交错提交 32 张图，检查共享及独立资源读回。
- TestDeferredGraphQueues 使用独立图形与计算队列。计算写、图形读、计算覆盖、图形再读，两个后端实际提交数均为 1、2、2、2，额外提交是旧所有者释放。4 张图无逐批 CPU 围栏等待，实测 GPU 队列等待与两次读回匹配。TestGraphSubmissionFixture 验证多个读者、同队列合并、旧代与溢出。
- h2-fallback 设置 CASCADED_TEST_DISABLE_TIMELINE=1，在 Vulkan 上两例回退到同一图形队列，普通图每图一次围栏等待。h2-fault 在独立 Debug 进程设置 CASCADED_TEST_FAIL_GRAPH_HANDOFF=1 单跑队列用例。Vulkan 在 release 后中止，D3D12 跳过一条真实队列的尾信号，均拒绝重用并正常退出。
- window.csv 来自 `python Tools/profile_graph_submission.py --build out/build/x64-debug --output tmp/h2-debug-window --project Mesh3D --surface window --runs 1 --verify-merged`，核对普通合并路径、取图与重建。

## Review Log

初版并发测试预录全部图时错误地复用了借用输入，两个后端都读到最后一组数据。改为预录时复制。另组逐图提交后立即覆盖输入仍用借用模式。公开绑定面保持不变。

延迟回收上限为 Vulkan 两个图上下文、D3D12 四个延迟槽，达到上限后等待复用。峰值由固定槽数组限制，非驱动物理显存测量。外部依赖保守覆盖整个原生对象及每个交换链图像，支持同一对象的不同句柄，未增加任意外部内存别名或独立 mip 状态。独立计算队列仍持有资源时，Vulkan 直接上传或设备本地读回会拒绝不安全访问，应先用图完成所有权交接。计数耗尽时拒绝发号并要求设备重建。
