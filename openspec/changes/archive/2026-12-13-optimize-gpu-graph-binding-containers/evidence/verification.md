# E0 绑定容器验收

## 作用域

2026-12-13 在 1353e5f 的样例录制代码逐次统计，按每次 Batch 或 Draw 计。Clear 无批次，TwoPass2D 两批各一绘制，每批参数 0、布局 1、每绘制缓冲 1（source 在 Pass）。Mesh3D 每个对象一批一绘制，每批参数 1、布局 1、每绘制缓冲 1，默认场景三个对象。

- DrawCall 私有 m_BoundVertexBuffers 经 GetVertexBuffers 暴露为具体 unordered_map 的 const 引用。既有调用可以保存该引用，观察 SetVertexBuffer 的更新。
- DrawCallBatch 公开 ShaderStructDic 和 VertexInputDescMap。D3D12 与 Vulkan 组装资源时传递批次和 Pass 表的指针，按反射语义匹配布局，按流名取实际缓冲。D3D12 的 GPUPipelineInstance 也读取布局。
- CodeGenMain 按 unordered_map 识别记录字段，生成 RenderPass.BindingCodec 的字段读写，GPR2 通过原生 setter 录入。换类型牵涉公开字段、引用、生成和后端，不能靠长期保存两套数据来兼容。
- BufferHandle 的 ResourceHandleKey 使用 FullCompare，布局 HashObj 默认使用 SHA256。两者的复制成本不可互相替代。

## 对照与结论

环境为 Windows x64、MSVC、RelWithDebInfo、标准库容器。每个用例三个独立进程，各预热 5 次后取 31 个样本，共 93 次。P95 取排序后第 89 项。样本受系统负载影响，比较各进程方向，不能用绝对时间外推帧率。

- 分表结果见 tables.md。bindings.csv 中各阶段以整组 n 张表的纳秒值记录。每张表构造、逐项写入、复制一次、在副本逐项查找、销毁两份，分配在独立轮次统计。仅计算表本身申请的内存，不含外层数组、字符串和属性内部存储。map 为下标赋值，assign 为 insert_or_assign，vector 为线性连续表，inline1 内联首项后用 vector 溢出。
- 单项缓冲表连复制从 6 次分配降至 vector 的 2 次或 inline1 的 0 次。inline1 使表对象从 64 B 增到 240 B。单项参数和布局表也出现分配下降。但三个容器均有公开具体类型约束。紧凑版本仅作微基准，不推断整图收益。后续若迁移，优先设计只读遍历和查找 API，另行审核 CodeGen 与下游迁移，比较 24 B 的连续表与内联方案。
- 保持具体类型的 assign 未减少分配，参数和布局表没有稳定的计时优势。每绘制的缓冲表在全图另测，详见 graphs.md 与 graph.json（各进程原始纳秒值）。256 次绘制，single 为单批，many 为每绘制一批，包含图构建、条目数校验与销毁，未执行 GPU。每轮交换新旧进程启动顺序。单项单批原版三个中位数 1.371、1.332、1.288 ms，候选 1.160、1.840、1.739 ms，变化方向不一致。多批单项 P95 从 7.410 升到 10.964 ms，空表也有波动。按验收条件撤销候选，保留全部三张原表作为 E1 基线。E0 不宣称运行时提速。

## 复跑

```powershell
.\build.bat --config RelWithDebInfo --render-fixtures
$build = 'out/build/x64-relWithDebugInfo'
Copy-Item "$build/bin/CSharpHost.dll" tmp/e0-original.dll
python Tools/CodeGen/benchmark_graph_bindings.py --output tmp/e0-bindings.json
# 在 DrawCall::SetVertexBuffer 中临时改为 m_BoundVertexBuffers.insert_or_assign(name, bufferHandle)，重新构建后执行
python Tools/CodeGen/benchmark_binding_graph.py --bin "$build/bin" --baseline tmp/e0-original.dll --output tmp/e0-combined.json
# 恢复下标赋值并重新构建后执行
python Tools/CodeGen/check_graph_records.py --product-dir "$build/codegen/bindings"
python Tools/check_generated_graph.py --build $build
$env:CASCADED_EDITOR='0'
$env:CASCADED_TEST_OFFSCREEN='1'
foreach ($backend in 'vulkan','d3d12') {
  & "$build/bin/GPUBackendTester.exe" --test TestGraphBindings --backend $backend --headless 2
}
```

最终版 RelWithDebInfo 构建成功，7 类 51 个重载的确定性检查和异常输入检查通过。两个后端的 TestGraphBindings 均通过，两次图执行的像素哈希都是 14061280222994987139，缺失参数未清除上一帧。check_generated_graph 双后端三份图像逐字节一致，包含失效缓冲拒绝。旧字段 TestCSharpTriangle 初次强制离屏时缺少窗口系统，移除 CASCADED_TEST_OFFSCREEN 后用 --headless 2 在两端均通过。
