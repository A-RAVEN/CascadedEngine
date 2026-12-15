# H1 与 H3 离线复算

移除采集入口前后，分别把 H1 和 H3 归档中的 `environment.json` 与 `raw.jsonl.gz` 复制到空目录，随后在仓库根目录运行对应脚本。两轮均使用同一批归档样本。

```powershell
$archive = 'openspec/changes/archive'
$h1 = "$archive/2026-12-15-measure-vulkan-main-graph-idle/evidence"
$h3 = "$archive/2026-12-15-retire-viewport-graphs-on-completion/evidence/h3"
New-Item -ItemType Directory -Force 'tmp/h4-h1-replay','tmp/h4-h3-replay' | Out-Null
Copy-Item "$h1/environment.json","$h1/raw.jsonl.gz" 'tmp/h4-h1-replay'
Copy-Item "$h3/environment.json","$h3/raw.jsonl.gz" 'tmp/h4-h3-replay'
python -B -X utf8 Tools/measure_main_idle.py --summarize-only --output tmp/h4-h1-replay
python -B -X utf8 Tools/measure_viewport_frames.py --summarize-only --output tmp/h4-h3-replay
```

改动前、改动后和归档文件解压后的三份摘要逐字节一致。

| 实验 | 进程数 | 摘要 | SHA-256 |
| --- | ---: | --- | --- |
| H1 | 48 | `summary.json` | `4c4e81f3175afdfd5d2c69b2e6e3cb2b0c0f911c234ed8da80859fca46602e09` |
| H3 | 72 | `summary.json` | `e67387fbbe7a056b40bc043f0bc561bc1428f4c367fb8e9a50d34e94dde5ed21` |
| H3 | 72 | `overview.csv` | `31f47752c0b4ec33724ad67809bd5ef958bdd68c54e660800950cc7fbc197902` |

H3 的 12 组校验全部通过，历史结论为 `keep_synchronous`。两脚本收到旧在线命令、`--build` 或 `--resume` 时退出码为 2。提示分别指向 H1 的 `a788d7c` 与 H3 的 `be92e6b`，并给出离线复算入口。在线拒绝检查没有创建输出目录。
