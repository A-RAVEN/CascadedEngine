# E2 验收与复跑

## 构建与数据

2026-12-13，Windows x64，RelWithDebInfo 与托管 Release。先在 E1（a4069d1）执行 `.\build.bat --config RelWithDebInfo --render-fixtures`，将 out/build/x64-relWithDebugInfo/bin 下的 CSharpHost.dll 和 Scripting.Managed.dll 成对保存在 tmp/e2-before，再用相同配置构建 E2。原生编解码器正文参与绑定指纹，两版均使用自己生成的配套程序集。测试时不并行构建。

```powershell
$build = 'out/build/x64-relWithDebugInfo'
python Tools/CodeGen/check_graph_records.py --product-dir "$build/codegen/bindings"
python Tools/check_generated_graph.py --build $build
python Tools/CodeGen/benchmark_graph_transfers.py --output tmp/e2-transfer --batch-pass
python Tools/CodeGen/benchmark_graph_capacity.py --baseline tmp/e2-before --output tmp/e2-capacity
```

- transfers 中每个进程交替执行五条路径。均准确预留容量，copy 是 E1 原生追加语义。draw、draw_batch、draw_batch_pass 分别累计开启转移，batch_pass 保留逐 Draw 复制。build 包含构造和 Draw 循环，随后是批次入 Pass、Pass 入图和临时析构。最终图销毁、验证与 GPU 执行不计时。
- capacity 中只比较两版本同一负载的 Field 和 Replay，通过正式绑定提交预编码载荷。empty、shared、distinct 分别表示无绑定、共享一个命名缓冲、每绘制一个独立命名缓冲。分配探针的 vectorBytes 只统计当前 Draw 向量，沿用 E1 的提示与增长策略，不据此估算整个进程分配。
- 两组分别以三个进程、每进程预热 5 次后计时 31 次，每格共 93 项。summary.csv 包含各进程中位数、合计中位数和 P95（第 89 项），时间单位 ns。分段中位数不可直接相加。原始样本、运行环境和产物哈希在对应目录内。

## 资源与语义

每个独立 probes 轮次记录真实节点和数组地址，以及同一外部缓冲的强引用数。单批 10000 条时，复制路径创建 10000 个新绑定节点，批次与 Pass 的追加各复制一次 Draw 数组。临时对象销毁前，缓冲强引用数从 10000 增至 20000 和 30000。三层转移复用全部 10000 个绑定节点和两层数组，三个检查点均为 10000。两条路径临时对象销毁后均为 10000，最终图销毁后均归零。该计数不包括内嵌标量或哈希对象的复制。

- 逐项比较 E1 与 E2 的 GPUGraph.binding-model.json，去掉源码位置后 25 条方法模型一致。字段两个转移点、GPR2 三个转移点、图入口两个转移点均命中，51 条录制命令匹配。两个图入口各删除解码、错误条件、提前返回、转移调用、移动或返回对象检查，共 12 个负例均被拒绝。
- TestGeneratedGraph 在 Vulkan 和 D3D12 均通过。复用并修改原生及独立 C# 记录，执行并重复执行两张图，原图蓝底，修改图黑底。最后一个子记录失效后阶段、索引、图内容和临时资源引用均恢复预期。交换远近三角形顺序后 D32 遮挡与整帧结果一致。MRT 两份颜色输出和原图逐字节匹配。
- D3D12 首次在右侧像素读到黑色，修正索引视图起点和长度后变为绿色。保留字节偏移 4、元素偏移 1 和顶点基址 2 的回归用例。双后端 TestGraphRecording、TestGraphTransfers、TestGraphKernels 和 TestGraphBindings 另行通过。

## 结果与取舍

一万次共享绑定时，copy、draw、draw_batch、draw_batch_pass 的内部构图中位数依次为 44.22、43.38、31.85、20.06 ms；仅转移上两层为 20.62 ms。完整转移比仅转移上两层在无绑定时约慢 0.03 ms，但在共享与不同绑定时分别节省 0.56 与 1.06 ms。选择三层转移，避免为命名缓冲重复分配绑定节点。

与 E1 的配套生成入口相比，一万条 Field 的中位数下降 48.1% 至 54.4%，Replay 下降 41.3% 至 47.2%。三类绑定的 100、1000、10000 条记录均连续三轮改善，P95 同向。单条共享绑定 Field 的中位数从 23.2 降至 19.7 μs，P95 从 24.9 升至 27.5 μs；第一轮中位数从 23.2 到 23.8 μs，后两轮为 19.7 和 18.5 μs。小批尾延迟没有稳定改善，不据此承诺单次调用提速。

若后续平台的容器移动代价过高，先单独恢复 Draw 的复制追加，再比较 batch_pass 和 copy。任一层出现引用释放、快照或像素差异，撤回该生成点的转移并成对重新构建宿主和程序集。D3D12 的索引字节偏移修复独立于转移策略。

最终 RelWithDebInfo 构建为 BUILD SUCCESSFUL。另执行 `python Tools/check_viewport_graphs.py --build out/build/x64-relWithDebugInfo`，两后端的 Clear、TwoPass2D、Mesh3D、空工程在预览和游戏视口均通过，包含 Clear 旧路径对照、TestProjectRenderPipelines 与 TestReferencedSceneMeshes。取消强制离屏后，两端的 TestCSharpTriangle 也均通过。
