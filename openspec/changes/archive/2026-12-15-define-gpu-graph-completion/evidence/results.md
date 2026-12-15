# H0 完成语义回归

2026-12-15，基线 769e403。运行 `./build.bat --config RelWithDebInfo --render-fixtures` 成功。可绑定面审计 18 个接口、163 个方法、0 个问题，锁表未变。

before.json 保存改前两后端各四项原有测试。after.json 保存改后各十一项，均通过。用 out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe 逐项运行 `--backend <vulkan 或 d3d12> --test <报告内测试名> --headless 1 --report <输出绝对路径>`，进程超时 100 秒。

TestEmptyGPUGraph 记录空图、无效着色器、绘制、上传和仅呈现的提交数为 0、0、1、1、1。Vulkan 三次入队均在返回前完成，D3D12 上传返回时有信号且未完成。TestGraphSubmissionFixture 使用确定性模拟，覆盖队列暂停、恢复、未提交、部分提交、信号失败、等待错误及设备移除，没有对物理设备注入故障。

运行 `python Tools/profile_graph_submission.py --output tmp/h0-g2 --project Mesh3D --surface window --runs 1 --verify-merged`。checks.csv、raw.csv.gz 与 environment.json 对应此次回归。两后端各执行探针开关两种模式，反复复用槽位，Vulkan 稳定帧仍为两次提交、两次围栏等待、两次外层等待和一次呈现。单轮数据仅核对行为。

## Review Log

公开虚方法导致绑定审计失败，改为私有虚方法与内部友元入口。区分已入队、有效信号、已完成三种状态。恢复 Vulkan setup 区间，D3D12 阻塞探针仅包围实际系统等待。Vulkan 按交换链图像保留呈现信号量，H3 继续验证多窗口和代际退出。
