# RA-12 · 北京时间 2026-12-26 17:00 截止

基线 dbd76cae。a12_subject 从任务独立首读指出精确开关、模拟来源和旧帧混淆，a12_criteria 核对真实判据、负控和历史证据。两人均要求先修订。核实 VulkanWindowHandle.cpp 145–157、232，RenderBackend_Vulkan.cpp 2228–2241、2311；D3D12 RenderBackend_D3D12.cpp 1599–1614、1674、1715。D3D12 不借用未检查下标的动态窗口索引，不用恒真 IsValid。两端 GPUGraphExecutor.cpp 3131 和 VulkanGraphExecutor.cpp 3909 在真实 Present 前检查请求。原 TestEmptyGPUGraph 仅就绪，旧编辑器拒绝中止，均不足。采纳两人建议，新增 v2。PC 本地既有 Debug 和 RelWithDebInfo，离线构建，无登录或外部设备。

## 面向测试用例编程专项审查（设计）

- Hardcoding。精确 1 是显式调试协议，非应用特例。窗口尺寸、颜色和哨兵仅出现在测试。生产不读测试预期。
- Test Overfitting。输入影响所有合法受控 backbuffer 登记，保留窗口验证和自建图像。本来无能力不能借强制开关伪报模拟。检查非法字符串与发布版。
- Teaching to the Test。真实交换链、生产判定、实际呈现、两处可分辨像素。禁用真实判据后若仍有单独模拟拒绝即阻断。
- Benchmark Gaming。各进程以相同绘制和呈现验证效果，拒绝无窗口复制，不作为性能数据。
- Specification Gaming。Vulkan 用实际选定 usage；D3D12 用紧凑回读格式，不假造硬件位，不拿空 token 或 post-present 成像充数。
- Reward Hacking。独立期望、反向控制、真实命令记录和完成读数。历史 2026-11-22-editor-window-panel tasks 23–24、101 与 evidence 的 1.8 行 50–55、1.9 行 38–43、3.1-3.2 行 39–43 均表明使用模拟做红态。仅支持当时 E_EDITOR_CONTROL_PIXEL 响应，撤回其证明真实能力判定、仅 Debug 或实际硬件不支持的解释。保留正向像素和原件，不从摘录推断原始过程全貌。
- 封装。后端各自拥有判定、复制与同步。测试走公开契约，未新增公开槽。待两前审复核。
a12_subject 与 a12_criteria 复核 v2 支持开工，strict 通过。Common.h 274–310 的 E_INVALID 返回零。真实输入优先按该能力本已不可用解释，短载体和重复是后续独立校验；负控只接受明确错配，崩溃或超时不算。专项设计通过。

## 面向测试用例编程专项审查（实现，验收前）

- Hardcoding。Vulkan BeginBackbufferReadback 读 SupportsBackbufferTransferSrc，D3D12 从窗口描述读 format。两处只在 _DEBUG 且非 NDEBUG 时读精确 1。生产未读 CASCADED_TEST_EXPECT_BACKBUFFER，不按窗口名、尺寸、颜色或测试数据分支。未更改生成器、绑定及 CMake。
- Test Overfitting。所有窗口走同一入口。换合法格式仍以字节可用性和实际 usage 为准，真实 false 不被清成模拟，实际无紧凑布局也保留原输入。不改外部纹理分支。矩阵覆盖不等于所有格式、所有硬件均实测。
- Teaching to the Test。唯一使用条件分别是局部 transferSrc 与 GetImageByteSize 结果，只有生产拒绝分支返回。静态删去相应拒绝分支将使合法载体继续登记，模拟无法单独拒绝，null 断言会失败。此为代码推演。真实探针经 ExecuteGraphTracked，两个目标独立顶点，先申请再提交和呈现，之后 Wait。复制记录放在 copyImageToBuffer 或 CopyTextureRegion 之后，结合完成、内容、计数和哨兵，不以字符串代替真实效果。
- Benchmark Gaming。使用同一绘制任务和成功 Present，拒绝只免去窗口回读。未作性能比较；日志会在申请与复制时各额外输出一次，未申请路径不增加逐帧日志。
- Specification Gaming。保持实际能力、捕获重检及 barrier 所有者。仅测试程序按可观察 RGBA/BGRA 两种编码断言颜色，未知测试格式直接失败。未缩小生产输入。调试格式不可读不代表缺少 COPY_SOURCE 支持。
- Reward Hacking。Tools/check_backbuffer_readback.py 对每个进程清理继承的 CASCADED_* 变量，以独立矩阵规定期望。记录配置、二进制哈希、环境增量、报告、退出状态；负控必须为指定完整错配并符合实际读回与呈现，其他失败一律保留。没有用旧证据放行。
- 封装。窗口/后端私有判定与提交仍在所属模块，探针仅公开图、读回与状态契约。A16 代码与设计相符，待构建和实测。

## A16 验收和历史更正

out/ra12 同名 JSON 与日志保留命令、起止、环境增量和退出。debug（/bigobj）与 dev 非调试均 BUILD SUCCESSFUL，矩阵单独记录两个构建的 exe、双端 DLL 哈希和配置，检查开关字面量仅在调试后端，命令选择对应绝对路径 tester，未对进程已映射 DLL 做独立快照。

- matrix 18 个独立进程。双端 Debug 各未设、0、01、1x 以及 RelWithDebInfo 未设、1 共 12 次正常，登记、真实复制指令记录、完成各一，窗口中心红。Debug =1 两次模拟，Vulkan selected=1 effective=0，D3D12 格式 6→26、字节零。拒绝返回空，零登记、零窗口复制、零完成，哨兵不变。所有合法帧 Present 为 1/1，离屏中心蓝。四次额外反向期望均精确失败 backbuffer token expectation mismatch，退出 1，报告原样保留。
- 原 TestReadback 第一次 original 只设环境未传 --suite quiet，Main.cpp 的 ctx.quiet 取自参数，触发窗口监控，退出失败，未列为通过。改按相同参数加 --suite quiet 并保留监控的 originalQuiet，同时按原始建窗参数以窗口集成模式运行 originalWindow。两配置双端各 4 份成功报告，非空捕获与多 mip 拒绝均通过，8 份 PNG 哈希一致。均设模拟输入，未影响引擎自建纹理。
- A16 旧分支真实存在，旧验收确实用模拟拒绝；上文为历史证据补审，无意图归因。新结果验证调试模拟和生产判断在同一路径，开发机不提供天然不支持的证据。未验证 resize，未改原状态切换、交换链与同步。
CoreTests 退出 0，release 最终 build.bat 成功。待独立交付复审。
最终构建后再查当前两套 exe 与各 DLL 共 6 个 SHA-256，均与 matrix 及 originalQuiet、originalWindow 的 build.json 相符。
a12_delivery 独立复核原判据、实现与封装、两轮运行、所有报告及 206 项证据，首次中止未计成功，双端 6 个哈希相符。A16 修正通过，无开放专项问题，支持归档。
