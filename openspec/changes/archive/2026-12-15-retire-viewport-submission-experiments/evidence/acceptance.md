# H4 验收记录

2026-12-15，起点 b289a60。用 `build.bat --config Debug --render-fixtures` 构建。导出表通过 MSVC dumpbin /exports 对比，旧 RelWithDebInfo 输出中包含 11 个视口票据、等待观察和显存试验导出，H4 Debug 的 CSharpHost、两个后端和 GPUBackendTester 均为零。运行时代码检索无旧开关或票据入口。脚本的离线复算对照见 offline.md。

- 设置旧的 CASCADED_VIEWPORT_FRAMES=2 与 CASCADED_MAIN_IDLE_TRIAL=ABBA 后运行 `python -B -X utf8 Tools/check_viewport_graphs.py --build out/build/x64-debug --results tmp/h4-check`。24 个进程通过，计数、模板与像素读数逐行等于 H3 留存的 pixel-checks.txt，按 LF 归一化后的 SHA-256 为 b903b12f368e264db0c2cebae0c4f9f8c02cda6cd4eca53a40b3db702baa23e5。
- 迁入生命周期测试的窗口变更暴露了 Vulkan 旧尺寸问题。初次自动窗口的回调已收到 192×144，后台缓冲仍未切换。修复后原窗口被保留时也会在准备阶段前检查尺寸。两后端自动窗口首帧及稳定帧都核对真实缓冲大小。显式和自动路径都保留零尺寸、失败输出与关闭验证。触发预提交检查时，借用已被拒绝，宿主持有的原始图仍能成功执行。
- 独立进程执行 h4-native.json 列出的原生测试，参数为 `--backend <vulkan|d3d12> --headless 1 --test <用例> --report <文件>`。双窗口先后顺序每次交换，12 次共 24 次呈现。Vulkan 注入取图失败时没有任何提交、信号或呈现。
- Debug 修复后运行 `python -B -X utf8 Tools/check_viewport_lifecycle.py --build out/build/x64-debug --results tmp/h4-fixed`，10/10 通过。窗口修复前后各 12 项原生回归通过。
- 分析脚本补认 backendContext 和 presentFenceWait，后者随图像重用变化。运行 `Tools/profile_graph_submission.py --build out/build/x64-debug --runs 1 --project Mesh3D --surface window --verify-merged --output tmp/h4-prof-b`，两后端共 4 个进程的探针开关像素和提交核对通过。
