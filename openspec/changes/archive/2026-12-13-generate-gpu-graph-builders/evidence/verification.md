# 生成与失败原子性

2026-12-13，Windows x64 Debug。审查时把旧字段载荷与新回放载荷分开，明确原生默认表达式由 C++ 求值，保留原有提交入口。构建和以下检查均成功。

```powershell
.\build.bat --config Debug --render-fixtures
python -X utf8 Tools/CodeGen/check_graph_records.py
python -X utf8 Tools/check_csharp_host_readme.py --product-dir out/build/x64-debug/codegen/bindings
.\out\build\x64-debug\bin\CoreTests.exe
python -X utf8 Tools/check_generated_graph.py --native-only
python -X utf8 Tools/check_generated_graph.py
python -B -X utf8 Tools/CodeGen/benchmark_graph_builders.py --output tmp/graph-benchmark.json
```

- 构建输出 BUILD SUCCESSFUL，包含独立工程。CoreTests 退出 0，反向投影通过。宿主说明检查 0 项问题。
- 七种录制类型生成 51 个互不重复的命令。删除一个回放分支得到 writer/replay mismatch。重新生成逐字节一致。把 Draw 的 instanceCount 默认值改为 7，只改变 C# 默认参数。去除返回自身的证明，生成器报 GPUGraph.h:142:20 unverified recording method 并给出完整方法签名。
- 同一张已有 Pass 的图分别拒绝截断头、截断正文、光栅载荷写入计算入口、未知工厂编号及越界附件索引。每次捕获 GPUGraphException 后重新读取并对照全部 Pass 索引。失效缓冲另在托管侧定位到 Batch[0] Draw[0]。任一反例被接受或污染图都会使独立工程探针失败。
- 双后端结构、像素与实际等待见同目录 render.md。录制时间、分配及选择依据见 benchmark.md。
