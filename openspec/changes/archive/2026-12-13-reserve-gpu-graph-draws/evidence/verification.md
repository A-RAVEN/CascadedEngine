# E1 验收说明

环境见 environment.json，Windows x64 RelWithDebInfo 与托管 Release。起点为 E0 提交 741d754。计时覆盖 CPU 录制与提交到内存图；不含 GPU、预先编码的托管数据或图最终销毁。不同版本的原生解码器正文参与绑定指纹，即使格式不变，也要配套使用各自生成的 CSharpHost.dll 和 Scripting.Managed.dll。原生显式容量提示不改变 51 条托管命令。

## 复跑

1. 在 E1 提交上构建对照版。保留本次托管基准代码、原生容量提示与测试，使用 741d754 中的 Tools/CodeGen/CodeGenMain.cpp、Tools/CodeGen/GraphReplay.h.in、Tools/CodeGen/graph_records.py 与 CSharpHost/private/GraphBuilderBenchmark.cpp。执行 `.\build.bat --config RelWithDebInfo --render-fixtures`，将 out/build/x64-relWithDebugInfo/bin 里的 CSharpHost.dll 和 Scripting.Managed.dll 一起拷贝到 tmp/e1-before。
2. 使用 E1 完整代码按同样命令构建候选版。实测先留存候选版运行目录，再建对照版，比较时用 --bin 指向已保存的候选目录。还原完整代码后再次构建并核对。
3. 运行 `python Tools/CodeGen/benchmark_graph_capacity.py --baseline tmp/e1-before --output tmp/e1-capacity`。若只需重算归档结果，使用 --summarize-only 代替 --baseline 及其参数。
4. 运行 `python Tools/CodeGen/check_graph_records.py --product-dir out/build/x64-relWithDebugInfo/codegen/bindings` 和 `python Tools/check_generated_graph.py --build out/build/x64-relWithDebugInfo`。在 Vulkan 和 D3D12 各执行 GPUBackendTester.exe --headless 2 --backend 后端 --test 用例，逐项运行 TestGraphRecording、TestGraphKernels、TestGraphTransfers、TestGraphBindings。

## 数据说明

- 三轮各 5 次预热加 31 次计时，单格 93 项，P95 为第 89 项。各进程原始样本和 summary.csv 均以 ns 记录。results.md 对照中位数、P95 与逐轮改善次数。empty、shared、distinct 各指无顶点绑定、共享一个命名缓冲、每绘制单独的命名缓冲。
- Field、Replay 通过相同的 SubmitRaw 提交实际字段和 GPR2 载荷。Native、Reserved 在同个候选进程内比较原生追加策略。Estimate、Scan 通过相同的测试入口直调生成解码器，分别估算首条长度与精确扫描，只比较这两行。所有路径逐样本核对结构，候选另核对每个缓冲名。
- growth.json 在独立轮次重放相同向量追加序列。growth 为预留后的增长次数，capacity 为峰值元素数，vectorBytes 为各次向量申请容量之和乘 sizeof(DrawCall)。分配次数等于增长次数加一次非零预留，仅计本批 Draw 数组，不含其他容器或父级复制。无预留时三个入口都从空向量开始，显式准确提示、字段合法元素数与精确扫描均使用实际条数（本次均小于每批 4 MiB 预留上限）。

## 结论

1. 一万条记录时，原生准确预留的三组中位数下降 33.4% 至 34.8%，字段入口下降 31.6% 至 37.3%，回放下降 29.1% 至 31.3%，三轮均同向，P95 同步下降。100、1000 条也都改善。单条的原生中位数基本不变，共享绑定 P95 从 17.5 到 21.3 μs，未见稳定的小批收益，原生默认仍不预留。
2. 一万条的增长探针显示，无提示时 24 次向量申请，峰值容量 12138，累计 13694672 B。准确预留只申请一次，容量 10000，累计 3760000 B。低估一半后仍成功追加且发生两次额外增长。
3. 两种回放策略的一万条总耗时中位数差在 1.3% 以内，Scan 在共享绑定样本中的尾延迟较估算高。首条大小不能代表变长混合指令，生产路径选择按声明生成的精确扫描。空批无需预留，扫描不解析资源。若新增命令不支持扫描，生成期拒绝；若后续同负载尾延迟稳定退化，可改用 None 保留正常逐条校验。字段路径可撤回 ReserveDrawCalls 调用并保留最小字节验证。所有回退都要成对重新生成并构建原生与托管产物。
4. TestGeneratedGraph 对 NativePair 使用 0、1、2、4 条提示，双后端像素一致。字段及命令流错误输入均未改变已有图，恢复提交成功。三份生成图像与独立原生基准逐字节一致。7 类 51 个操作的生成确定性、失效缓冲、上传、计算顺序和双流检查通过。
