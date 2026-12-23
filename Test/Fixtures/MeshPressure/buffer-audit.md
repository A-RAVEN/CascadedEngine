# GM-02A Mesh3D 持久缓冲计时

```powershell
python Tools/check_mesh_pressure.py --build-dir <构建目录> --results <证据父目录> --objects 1000 --fine --buffer-audit
python Tools/mesh_buffer_audit.py <本轮证据目录>
```

首次命令只改写临时 Mesh3D 项目，运行两端各自的 wait 和 skip 对照，并写入 `buffer-audit.json`。第二条命令只读四个运行目录里的 `config.json`、`report.json`、`host.log`、`test_output/TestViewportGraphs*.log`、`rows.csv`、`rows.csv.freq`、`rows.csv.fine`、`rows.csv.buffers-v1` 和本轮运行根目录的汇总 `buffer-audit.json`。它重新执行帧数、上传与绘制、退出、清理和帧 37 哈希判定，比对原汇总后将 JSON 输出至标准输出。

`rows.csv.buffers-v1` 每行记录一次成功创建的持久缓冲。列依次为帧号、用途、Stopwatch 计时、描述符元素数、描述符步长与用途位。对象和相机使用只读类型化工厂，其用途来自接口契约。顶点和索引的用途来自调用的实际参数。元素数和步长均读取返回对象的描述符。细分计时的 `create` 列仍对应每次绘制的 `SceneParams.Create`。

汇总的 `samples` 是计时区间数，`operations` 是区间内覆盖的实际操作数。上传编排每个有更新的帧采样一次，操作数是当帧原始和类型化更新之和。提交每次图执行采样一次。参数块、绑定、绘制调用和批次的计时先按帧合计，操作数按绘制数统计。持久创建逐次采样。未执行阶段的采样数为零，耗时为 `null`。阶段内热点按各实测 CPU 区间总耗时排序。比较常规路径时使用各后端的 `skip`。
