# H3 视口双帧对照

2026-12-15，基于 c43a4d6。结论为默认保持同步，仅在显式选择 `CASCADED_VIEWPORT_FRAMES=2` 时试用。保留原始同步审计与采样文件，新增结果位于 evidence/h3。

## 判断依据

两套后端、三种工程、窗口与离屏共 12 组，72 个独立进程，3,384 帧。每组同步与候选各三个进程，各取 31 个预热后的稳定帧，另列首帧、五帧预热、普通读回、调整尺寸、稳定与恢复和六帧变色校验。关闭 H1，按 AB、BA、AB 交错。1,116 个候选稳定帧中，256 次在开始下一逻辑帧时观察到上一帧未完成。全矩阵未超过两帧，12 组正确性通过，7 组达到本次试验的性能门槛。

窗口整帧 CPU Tick 与输入标记到呈现请求代理，单位为毫秒，箭头前后分别为同步、双帧。数据为每模式 93 个稳定帧合并分位数。停止条件另看各独立进程和三个配对差值，三对样本不代表其他设备。

| 后端 | 工程 | Tick P50 | Tick P95 | 输入代理 P95 | 观察到重叠的帧数 |
|---|---|---|---|---|---|
| Vulkan | Clear | 0.907 → 0.577 | 2.099 → 0.937 | 1.599 → 0.557 | 6 |
| Vulkan | TwoPass2D | 1.204 → 0.728 | 2.506 → 1.169 | 2.003 → 0.872 | 16 |
| Vulkan | Mesh3D | 1.582 → 1.235 | 2.641 → 1.774 | 2.299 → 1.358 | 10 |
| D3D12 | Clear | 0.913 → 0.807 | 3.185 → 2.893 | 1.159 → 2.735 | 14 |
| D3D12 | TwoPass2D | 1.421 → 1.276 | 2.504 → 2.062 | 1.761 → 1.420 | 9 |
| D3D12 | Mesh3D | 1.941 → 1.563 | 2.884 → 2.597 | 2.524 → 2.294 | 3 |

- Vulkan Mesh3D 窗口批次等待独占 P95 从 1.030 ms 降至 0，帧间隔 P50 从 1.620 降到 1.279 ms。Vulkan 窗口观察到后端上下文 0–3，D3D12 为 1–4。主图和呈现图同属一帧，每个槽的纹理与采样绑定分别稳定。
- D3D12 Clear 窗口的 idleWait 独占 P95 从 2.388 ms 降到 0，但复用槽位等待 P95 从 0 升到 1.520 ms，输入代理长尾变差。D3D12 Mesh3D 离屏配对收益方向不一致。两后端的 Clear 离屏和 Vulkan Clear 窗口均有进程未观察到重叠。
- DXGI 本地显存逐帧采样峰值最大增量为 147,456 字节，见 D3D12 Mesh3D 离屏。这是进程局部用量的采样，不足以估计分配器复用成本和分辨率放大后的占用。输入为测试进程在 Tick 前注入的序号，只追踪到同帧呈现请求或离屏主图分发，未覆盖硬件输入、桌面合成或显示扫描。
- 后端记录真实提交和呈现次数。普通场景回读和六个不同颜色的校验帧均在计时轮外，比较对应像素及整图哈希。窗口与离屏的目标尺寸随 320×240 → 240×240 → 320×240 变化，D3D12 首帧及稳定帧同时核对实际后台缓冲资源尺寸。Mesh3D 导入期间额外的无输入背景帧不参与配对。

## 复跑与回归

```powershell
.\build.bat --config RelWithDebInfo --render-fixtures
python -B -X utf8 Tools/measure_viewport_frames.py --output tmp/h3-matrix --resume
foreach ($mode in 1,2) {
    $env:CASCADED_VIEWPORT_FRAMES="$mode"
    python -B -X utf8 Tools/check_viewport_graphs.py --build out/build/x64-relWithDebugInfo --results tmp/h3-check-$mode
}
.\build.bat --config Debug --render-fixtures
python -B -X utf8 Tools/check_viewport_lifecycle.py --frames 2 --build out/build/x64-debug --results tmp/h3-debug-lc
```

把 h3 中的 environment.json、raw.jsonl.gz 复制到空目录 tmp/h3-replay，运行 `python -B -X utf8 Tools/measure_viewport_frames.py --output tmp/h3-replay --summarize-only`。已离线复算并比对全部结构化指标。overview.csv 含整帧摘要与拒绝原因，summary.json.gz 含按进程和阶段划分的分位数、等待和显存，原始压缩包还含每帧 CPU 事件。用于正式采样的程序指纹见 environment.json。之后加入的双窗重排和模拟取图失败仅编入 Debug。

- RelWithDebInfo 同步与双帧各 24 项，计数与像素摘要逐字一致。Debug 双帧 10 项生命周期通过，包含显式旧入口、自动入口、空回调、丢弃、异常、零尺寸、预览与游戏交错、停止试玩和切换脚本。详见 checks.json 和 pixel-checks.txt。
- 首个有输入标记的回调返回后、提交前检查旧图、设备、颜色、嵌套颜色与深度附件。延迟 UI 预约并取消截图，确认 B 可先回收、A 不能提前复用。真实合成由编辑器提交后回填完成点。截图测试在真实读回结束后归还。当前帧宿主每线程只允许各一个尚未安排的 UI 与截图预约。
- Debug 设置 `CASCADED_VIEWPORT_FRAMES=2`，在独立进程使用 `GPUBackendTester.exe --backend <vulkan|d3d12> --test <用例> --headless 1 --report <报告路径>`。TestEmptyGPUGraph、TestGraphSubmissionFixture、TestDeferredGraphTransfers、TestDeferredGraphQueues、TestImGuiDockingSceneView、TestImGuiMultiViewport 共 12 项通过，见 h3-windows.json。Vulkan 注入取图过期后未提交或呈现，重建后两后端各 12 次双窗口交替顺序、24 次成功呈现。本机启用了 VK_KHR_swapchain_maintenance1。无呈现围栏设备的兼容路径未在本机验证。
- 再设 `CASCADED_TEST_FAIL_GRAPH_HANDOFF=1`，单跑两后端 TestDeferredGraphQueues，成功隔离提交前缀与未发出的信号，见 h3-failure.json。设备丢失通过受控夹具覆盖，没有让物理 GPU 掉线。
