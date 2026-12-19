# S8 执行记录

基线 31d5d66。北京时间 2026-12-19 18:48 开始，目标 22:00。当前 PC，x64-relWithDebugInfo，按后端分别运行 GPUBackendTester。测试材料位于 Test/ShaderParameters，S6 已链接并有 out/s6/exports 与实际编译结果。使用公开着色器库、图、读回、已有 GraphDependencyProbe。不引入设备接口，不把内部描述符暴露给应用。

## 验收设计 r1

两份前审均指出对称求和掩盖错槽、采样器选择及未访问字段会造成误判。另有材料缺少可写纹理与缓冲数组、原始 mixed 和 multi 的 Vulkan 非法、不能靠像素证明图依赖、以 count × stride 复制尾部越界等问题。采纳如下。

- S7 的 TestShaderObjects 扩展 CPU 侧证据。两目标 mixed 用生产绑定计划核对三组各四张纹理、三项采样器、常量及各自表内位置，不能将原始 mixed 或 multi 送去绘制。VK set0 binding 0/1/2，DX space0 b0、t0 起、s0 起。另用小型真实链接的结构化缓冲数组核对数量、位置、访问。数组位置 9 逐项核对，不用逻辑游标自证。生产区间函数核对精确、少一字节、空复制、乘加溢出，独立预填首尾哨兵，DX mats 有效区间 [16,100)，Vulkan end 在 112。对资源和采样器两类范围缩短一项，报告字段且整批不能发布，不故意向 GPU 提交错误命令。
- 单独的离屏模块保留原始 frag 材料，按模块区分类型名，补顶点入口。resources 的 first、三个 mats 和 last 分像素，核对首尾同空间哨兵。single 四个纹理、tint、rough、lead/end 分开读。Boundary 中 value、cb、nested 分开读各自 scale、纹理及采样器，另读首尾。VK set0 binding 0 至 5、set1 binding 0 至 2，DX space0 b0 t0 s0 b1 t1 s1、space1 b0 t0 s0。再测直接 SamplerState 数组。采用固定索引、4×1 非均匀纹理，R 标识纹理、G 标识纹素，点采样 SampleLevel 0，UV (1.375,0.5) 使 Repeat、MirroredRepeat、ClampToEdge 命中 1、2、3。按输入表独立判定每个像素，分别只交换纹理或采样器核实所有变与不变项。
- 额外模块计算写 RWTexture，另一图采样相同外部资源读回，提交间无 CPU 等待，两图唯一交集为该纹理。依照 DeferredGraphsTest 记录生产计划访问类型、两次真实资源发布与队列事件、GPU 实际结果。同队列无需显式跨队列等待，不外推为跨队列已覆盖。
- 完整 build.bat 及双端 TestShaderObjects、TestGraphKernels、历史库和上述新测试，原始日志保存在 out/s8。S10/S13 的生成与完整双实例绘制留在对应项。

两位审查员独立复核 r1 后放行。在不同空间直接绑定同号采样器数组，single 只换纹理，多采样器样例验证采样器互换。常量短一字节也要保留字段路径和整批未发布证据。

## 实施及首轮定位

普通值与资源共用 ShaderBindingPlan。按反射字段次序推进各维，将行优先的数组索引与各自空间、寄存器类别及表起点分开。CB 保留当前空间，PB 建立下一空间，使用 linked 布局的容器偏移。v3 的常量上传与图使用同一批参数，v1/v2 保留原来的对象路径。任一描述符或字节区间不够时抛出带路径的诊断，图提交前先检查范围。两端对同一着色器模块的阶段可见性取保守范围，可能增加同步和描述符准备成本。

首轮构建和增量重建见 build-r1.log、ninja-r2.log。results-r1.json 中 Vulkan 四项通过，D3D12 的三项失败均保留。原测试用普通提交后立即判断完成与否，改为按已有的延迟提交契约等待实际完成点，离屏 79 个像素通过。r2 的生产图只有队列信号没有纹理发布，计算图还报告了设备移除。将 D3D12 纹理和缓冲读写用途从模板探测分支移到各自明确类型的分支，且对空用途和空阶段诊断，r3 恢复两图对同一纹理的发布、图形队列等待和全部读回，计算图也通过。未单独归因为编译器错误。

r4 的回归发现完整工程两端 TestCSharpImporter 固定摘要不符。S6 的 v3 以前缀保留 v2 全部字节，绑定表属于其派生缓存。保留旧版序列化字段，在发布前和挂载时再由布局重建实际表。固定摘要、反射输入、旧库和独立字节复建判据不变。

## 复验

- out/s8/logs/build-r2.log 为完整 build.bat --with-tracy --offline-fetch --no-configure --render-fixtures。python -X utf8 -B Tools/shader_target_layouts.py --root out/s8/rebuilt-r1 --prepare 复建两端完整工程与 Mesh3D，layouts-r1.log 四份字节与基准一致。
- GPUBackendTester.exe --backend vulkan 或 d3d12 --test 名称 --headless 10 --report 对应独立文件，results-r5.json 实测 10 份均通过。TestShaderObjects 两端通过物理范围、起点和容量反例。TestNestedShaderBindings 每端 12 次绘制共 79 个像素逐 RGBA 比对。TestShaderImageDependency 两端都记录计算队列 2@1 到图形队列 1@1 的同纹理发布与 GPU 等待，四个采样值逐项一致。TestGraphKernels 和 TestCSharpImporter 通过。保留 .detail.log、标准日志与独立报告。

复用 out/s8/rebuilt-r1 作为 CASCADED_LAYOUT_FIXTURES。results-r6.json 中另 12 个用例在两端 24 份单例报告全部通过，含历史库挂载、结构化缓冲、常量子对象、外部纹理和图队列。CoreTests.exe 的 core-r2.log 以及 Tools/check_generated_graph.py 的 out/s8/generated-r2 均通过。

## 交付复审

独立复审核实了 r5、r6 的单例报告和两端逐像素序列，发现 D3D12 本地图资源的两处 EnsureResourceView 把按值生成的分配结果按引用返回，见 build-r2.log C4172。两处改成按值返回，清理同路径上临时空对象引用，非法视图在提交前报告异常。负例实际调用生产 CheckShaderBindingCapacity 和 CopyShaderBytes，核对少一项或少一字节的路径与拒绝、字节哨兵未动。整批未提交还通过后端验证与提交调用顺序核对，未故意制造驱动越界或缩小硬件表。图内缺失和步长错误另有真实零提交记录。使用单 mip 纹理，不能从本轮结果推断 Vulkan 图内局部资源的多 mip 与多层子视图行为，旧路径仍可能使用默认视图。

C4172 对应修改由原复审员复核，build-r3.log 无此警告，results-r7.json 17 份 D3D12 单例、generated-r3 两端以及 core-r3.log 通过。复核另发现 TextureResourceAllocationInfo::EnsureResourceView 在非法枚举时缺少返回，补充显式拒绝。build-r4.log、results-r8.json 的 17 项 D3D12 和 generated-r4 两端重新通过。

最终复核确认新增分支、两类相关警告消失和重跑证据，无剩余阻断。下一项 S8.5 负责单实例替换。
