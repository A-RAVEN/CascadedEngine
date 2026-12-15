# H1 · 主图设备等待对照

2026-12-15，基于 ad015ef，RelWithDebInfo 与托管 Release。执行 `./build.bat --config RelWithDebInfo --render-fixtures` 和 `python -B -X utf8 Tools/measure_main_idle.py --output tmp/h1-main-idle`。复制 environment.json 和 raw.jsonl.gz 至空目录，在同一命令末尾加 --summarize-only 并指定该目录即可复算。summary.json.gz 为复算结果。每组四个进程，每进程 ABBA 或 BAAB 两轮，A、B 各 64 个无细粒度探针的稳定帧。首帧、读回、调整尺寸和每块 1 个探针帧单列。

| Vulkan 窗口 | A / B 整帧 P50 µs | A / B 整帧 P95 µs | 块配对差 B−A µs | 95% 重采样区间 µs |
| --- | --- | --- | --- | --- |
| Clear | 1115.7 / 919.95 | 1573.6 / 1284.8 | −166.46 | −347.28 至 −113.25 |
| TwoPass2D | 1424.65 / 1216.9 | 1903.5 / 1699.9 | −228.81 | −273.48 至 −141.93 |
| Mesh3D | 1818 / 1667.6 | 2607.2 / 2371.5 | −193.16 | −299.38 至 −54.91 |

48 个进程的像素、呈现、围栏与提交计数检查通过。仅目标路径每帧减少一次设备等待。Mesh3D 探针帧主图围栏中位数从 121.85 升至 169.65 µs，取图 0.7 至 0.8，呈现图围栏 62 至 55.25，Present 89.15 至 90.65，帧尾等待 164.35 至 162.85。无槽位阻塞记录。每块紧接探针的首个稳定帧中位数从 1872.6 降至 1600.25 µs，未观察到全部等待转移。每种模式仅 16 个探针帧，不能据此归因调度变化。

## Review Log

逐帧核验身份、主图完成、实际队列和窗口数。旧入口和预览另外运行 `Tools/check_viewport_graphs.py --build out/build/x64-relWithDebugInfo --results tmp/h1-legacy --project Clear`，设置 CASCADED_MAIN_IDLE_TRIAL=BAAB，两后端共八项通过。多窗口、非单一提交和混合队列的资格判断使用模拟输入，未启动真实并发上传压力场景。候选仅供专用单线程测试宿主使用。保留实验，普通宿主仍默认同步。后续 H2/H3 不设置本实验变量。
