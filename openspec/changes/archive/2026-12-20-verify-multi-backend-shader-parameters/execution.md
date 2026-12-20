# S13 实施与验收记录

基线 547834c。北京时间 2026 年 12 月 20 日 11:55 开始，目标 14:30。当前 PC 现有两后端、Shader 编译器、.NET 及编译工具可用。沿用 S12 的 Slang 2026.24.2、x64-relWithDebugInfo、Tracy 和本机构建缓存。无需外部设备或登录。

## 前审修订 r1

A 从原题与两份 shader 独立推导出四像素含义，指出必须排除矩阵对称、只读第一条记录、仅重复执行旧 B 或把两次单端进程拼接。B 指出默认目录与构建不一致、加筛选跳过场景测试以及旧 v2 漂移对照风险。核实脚本入口和主规格后固定下述判据。

### 迁移对照

- 在任何 Mesh3D 迁移前和迁移后分别执行 build.bat --with-tracy --offline-fetch --no-configure --render-fixtures。在 out/s13 下分开保存结果和迁移前样例程序集。仅在基线前完善测试脚本将 TestReferencedSceneMeshes 已写出的 scene-*.png 从独立临时目录复制到当次结果目录，避免丢失原件。保持原有断言和运行次序。
- Tools/check_viewport_graphs.py --build out/build/x64-relWithDebugInfo --results out/s13/viewport-标签 不筛选。每个后端分别对比 Mesh3D preview、game 的三帧完整读回哈希、draws、indexed、depth，保留零尺寸、恢复和窗口尺寸变化断言。逐端比对 camera、reverse、moveNear、restoreNear、missingBlock 图像与既有像素判据，中心遮挡依次红、红、绿、红。核对当前帧缺少 sceneParams、其他三个绘制及单次提交。旧代码的几何原始上传与其他动态测试保留。
- Tools/check_shader_editor.py --bin out/build/x64-relWithDebugInfo/bin --backend vulkan 或 d3d12 --legacy-dir out/s6/v1/assets --v2-dir out/s6/v2mesh/assets。两端四个库的摘要与 Test/ShaderParameters/Legacy 对应原件一致。逐端保留 tmp 工作区、逐例报告和读回。每例执行时检查保存结果，下一例开始时清理同一路径的 Level.scene，各工作区只留末例场景。根据报告和日志核对所有原用例，包括自定义块类型、第三方同名库、旧版重导入、v2 绿色着色与 v2 漂移、当前布局漂移、失败回退。迁移前后 column-major 均真实反射、生成并编译匹配其项目版本的代码，保留原判据。
- 迁移样例常规 v3 相机和对象使用清单 v2 生成记录、类型化缓冲、图上传和对象字段，缓存按上下文隔离。仅对原有历史布局或自定义名称兼容入口保留受验证的旧路径，不能把任意新契约失败当成兼容。按项目原有保护规则检查生成与只读模式。运行四项 Tools/check_shader_layouts.py、check_shader_parameters.py、check_shader_compatibility.py、check_project_shader_parameters.py，显式用本次 bin。网页手册自包含，两个语言按实际编译调用给示例。

### 双实例

- GPUBackendTester 同进程同时持有 RenderBackend_Vulkan 和 RenderBackend_D3D12。--backend vulkan 和 d3d12 分别指定首端，交错预热、读回；两语言均用相同的生成类型独立创建、上传、绑定，原生宿主执行与读回。C# 通过已有宿主按名取函数表、传入真实实例和工程程序集，沿用图探针的宿主保活方式。普通应用无全局后端、新 Device、手填偏移或布局分支。本批测试入口只在测试路径启用。
- Test/ShaderParameters/Typed/Shaders/Test/Probe.slang 中 ProbeData 对应设计中的 LayoutProbe。每端使用同名库 Shared、两个原始逻辑记录，所有输出量为 k/255，RGBA8 UNORM 四像素逐通道精确比较。记录 0 的 axes[0][2]、axes[1][0]、pair.weight、pair.uv.xy、tint.z 依次用 17、29、41、53、67、79，记录 1 用 97、109、127、139、151、163。未选 axes 分量分别用不同值。Vulkan 与 D3D12 纹理红分别 193、223。偶像素为两个 axes 值、weight 和 A 的 255，奇像素为 uv、tint.z、实际采样红。B 仅把偶像素 alpha 改成 0。期望来自逻辑输入表，禁止用写入器回解作为预期。记录 PID、实际所有者、库版本、目标、资源步长 160/140、像素与期望。核查 axes 和 pair 的目标位置 112/104 与 144/128。不从此推断未输出字段。
- 两语言分别给有效块传入另一实例同类型资源，必须在设置或验证时因所有者拒绝，未提交错误图，随后本端正常。两端交错读回后仅替换一侧，版本和输出都变化。重放同一旧图 A、新图 B、同一旧图 A，逐次执行并真实读回。用错误清单或过时版本触发同入口替换失败，当前版本仍为 B，新构图再读 B。全过程核对未更新一侧版本及输出，释放更新侧图与对象、清除登记并由模块所有者实际释放该实例，核对具名查找不可取，默认引用不得悬空，另一侧继续构图和读回。窗口宿主和旧单端默认入口复跑。只注销名字不能充当释放。

### 兼容与归属

B 补充的旧命令输出重定向、默认托管缓存、WebRenderSpike 与导入器关联均需处理。保留原 Mesh3D v1 清单与代码、旧 --output 和 --check 行为，增加独立的清单 v2 和生成文件，在 render-fixtures 构建时一同核对。提供真实的历史强类型路径，保留旧密钥比对，当前 v3 正常绘制必须经过新对象和写入器，有明确运行时证据。迁移不改 shader、输入几何与相机。核对引擎现有 CRenderBackend::Release、模块具名表、宿主默认别名与预热缓存。原生对象由所属工厂按原销毁顺序收尾，单侧释放要真实调用后端释放，并禁止再次取得。检查共享登记是否由被释放方持有，避免误删存活侧。选择第二个加载的后端为更新与释放侧，双端顺序互换，不依赖默认项恰好是哪一个。特意让测试覆盖一次默认别名指向释放侧并在释放前清理。保留原默认单端工程行为，不以改变图形 API 工作流达到验收。

两种加载顺序同步交换调用次序。用同形外部纹理验证 owner 错绑，拒绝时不执行图，修正后实际提交读回。使用过时的 A 做 expected，要求明确 stale 诊断，并检查版本和摘要。释放后按名重取存活侧并新录图，默认可空或指向存活者。双端 TestCSharpStructuredBuffer 与 TestCSharpTextureSampling 保留旧动态按名正例。

r1 已经前审 A、B 独立复核通过，冻结原场景采样 (0,.1)，失败候选用过期 A 版本。

## 迁移前基线与实现

logs/build-baseline.log 为 BUILD SUCCESSFUL。out/s13/baseline-fixtures 保存迁移前程序集，viewport-baseline 保留双端原始 PNG、报告与日志。Mesh3D 预览的宽、方形哈希分别为 4808192812169888431、4049307611125120967，游戏为 8892672478210364947、1576378931916050171。两端各自恢复，原场景用例通过。logs/editor-vulkan-baseline.log、editor-d3d12-baseline.log 共 26 例，原始目录 tmp/shader-editor-vulkan-kj6p3vik 和 tmp/shader-editor-d3d12-fq51b56x。两端均含真实 v1、v2、v2-drift。上述进程均结束后才生成新 Mesh3D 参数并迁移样例。

补充公开 ShaderStruct.GetLayoutGeneration，返回所持目标布局代际，在同一后端同一个库内比较，无目标布局返回零。避免项目解析异常文本或猜缓冲大小来选择历史兼容实现。通过原 CodeGen 发号，566 个槽，审计汇总首次漏计新增的一行，修正后 178 项一致。ShaderImporter 持有编译器与诊断，无 GPU 设备回指，工厂按原逆序回收。WebRenderSpike 按拥有的登记释放。两端测试在次端注销前后分别执行 drop、invalidate 和 survive，使默认托管借用在实际 Release 之前失效。

## r1 实测及异路径修订 r1.1

logs/build-r1.log 完成 render-fixtures 构建。python -B Tools/check_multi_backend_parameters.py --results out/s13/dual-r1 分别在 PID 39436 和 37896 中同时加载两端。Vulkan 首端时 C# 在次端读回的图 0x2127b955be0、0x2127bab4b30、0x2127b955be0 对应直连队列 4、6、8 和代际 1、2、1。交换加载顺序同样核对两种语言。日志含所有像素、实际绑定缓冲和版本，两个同形错绑先检查 owner 拒绝。清别名后原默认在实际释放前显示 oldDisposed=1。logs/compare-r1.log 和 viewport-r1 覆盖两端对照的 12 帧和 10 张 PNG，逐项相同，常规首帧 typedUploads=4、typedDraws=3、legacyDraws=0。

独立实现复审指出生成代码限定 Shaders/SceneColor.slang，其他模块用相同类型名时可能误选。前审 A 指出改名后不能凭绿色断定所选库和入口，B 确认沿用 third 入口才会检查预览和 Play 且必须核对该例自身日志。两份意见一致，固定 r1.1 额外用例，保留原有全部对照。把含原声明与绿色输出的独立 Alternate.slang 和 CameraData.hslang 编译到新包目录，仅用新库和清单替换 ExamplePackage，确认摘要与版本和项目的红色对照。实体以白色引用 Example::Shaders/Alternate，存盘重开引用相同，原 third 像素判据通过，实际绘制的 Example::SceneParameters 代际非零、typedDraws=0、legacyDraws=1。兼容路径仍要先核对原有布局键。静态核对同代两种入口的缓存键不冲突，不声称同一帧实测混用。

## r1.2 补审绑定产物基线

实现复审指出 csharp-bindings 主规格需要逐文件封存。r1 之前已全绿构建（build-baseline），原产物目录已由标准发布流程正常替换，没有当时独立复制的 547834c 全量清单。以下为事后复现与正式换锚，不能倒推早先各项已执行过换锚。A 要求保留历史原件、固定预期、不以文件名代替归因，B 指出 stamp、旧锚缺失、脚本自检掩盖异常及依赖路径污染风险。

- 保留 12 月 8 日 route-window-input 完整带头历史锚及 12 月 13 日 refactor-codegen-binding-model 历史清单的原始字节，跨期差异单列。12 月 16 日只记录 6 个产物，不能作为全量依据。
- 用 git archive 从 547834c 提取绑定相关源码、头、审计、锁和原脚本到 out/s13 独立目录，正式 _emit_bindings 使用同一 CodeGen.exe、缓存中的依赖及生成头，把源码包含目录全部指向提取目录。检查工具报告的依赖不读取当前工作树的绑定源码。重取复现件及当前完整产物的相对路径与 SHA-256，只排除根部 .bindings.stamp.json，按 build.py 的 _binding_products 核对。逐项打印新增、消失及变化。预期仅 ShaderStruct 的 C++、C#、模型及两份原生和一份托管指纹。核查内容仅为 GetLayoutGeneration 槽 176、行位移和指纹传播，其他变化须定位处理。
- 更新 check_binding_baseline.py 默认锚和旧锚关联性校验，旧清单应存在、完整并符合指定摘要，正式全量对账和自检均不能放过缺失或额外产物。缺旧封存负例只对临时副本演示，核对非零、明确诊断与恢复后的零退出。同样检查旧件由新件冒充时不能通过。

## r1.1 修订结果

两名输入与判据复审者在复核后放行 r1.1。按模块名、类型和布局代际选择新路径，缓存键加类型化标记，避免同库同代相机的两种上传互相跳过。logs/build-r2.log 为 BUILD SUCCESSFUL。logs/editor-*-r2.log 两端各 14 例，证据在 tmp/shader-editor-vulkan-cr_5ju48 和 tmp/shader-editor-d3d12-37ool0z4。alternate 分别使用独立编译的包，并断言非零代际对应的兼容绘制。场景脚本及 out/s13/compare.py r2 再次通过。所有基线图像留在 viewport-baseline 及 viewport-r2。

其余证据为 logs/results-r1.json（44 项含两端动态旧接口），graph-normal-r1、graph-managed-r1（check_generated_graph.py 含 --managed-only-project），logs/shader_layouts-r1、shader_parameters-r1、shader_compatibility-r1、project_shader_parameters-r1 各 .log。使用 out/s6/command.cmd 调用四项脚本并显式给 --bin out/build/x64-relWithDebugInfo/bin。最后一项从手册直接提取清单和 shader，重新生成，再把网页的两段代码交给 .NET 8 与 MSVC 编译成功。Vulkan 与 D3D12 的历史库清单和布局漂移对照均保留。

换锚 r1.2 前审双方复核放行。归档时按未声称历史原始基线的方式留存复现，历史清单保留原文。

## 换锚结果

out/s13/reproduce.py 使用 547834c 的 build.py、头、绑定工具源码、审计表与锁生成对照。第一次提取指定了仓库没有的 *.hpp，Git 拒绝。移除不存在的通配符后 logs/repro2.log 记录 390 个依赖和 301 项产物，依赖检查没有当前工作树的绑定源码混入。当前目录 301 项均与构建时记录相同。evidence 下 history-1208 与 history-1213 是两份历史清单，bindings-before 是换锚前复现件，bindings 是当前锚。binding-delta 按路径区分三个阶段，前两个跨期差异分别为 6 和 99 条，不能作为 S13 的增量。

本次 301 项中 295 项逐字节相同。logs/anchor-detail.diff 只出现 ShaderStruct 的两个桥和一个绑定模型，及 BindingFingerprints 的两份 C++ 头和一份托管文件。原有签名逐项剔除行号后相同，追加 GetLayoutGeneration，表从 21 槽扩至 22 槽，偏移 176，接口指纹由 FAD725A70274E383 更新为 61E9FD285D4E9418，整体指纹更新为 3F5898626583425F。旧锚缺失、以新冒旧的正式脚本退出码均为 2，恢复封存件后为 0。旧件、当前件、自动查找和脚本自检记录在 binding-verification.txt，logs/audit-r2.log 为 178 项零问题。

## 归档复核

实现复审发现同名异路径模块可能走固定生成入口，以及绑定基线漏记。修复后以两端 alternate 用例和换锚复现核对，复审者支持归档。执行复审逐项核对 36 次读回共 144 个像素、12 帧、22 张 PNG、迁移前 26 例和迁移后 28 例编辑器结果、44 份报告及两组各 301 份绑定产物。手册已明确 v1 示例及 IShaderLibraryMounts::ReplaceShaderLibrary，证据说明已限定场景保留范围，复审者复核后支持归档。

默认配置恢复 CA_SHADER_LIFETIME_PROBES=OFF。build.bat --with-tracy --offline-fetch --no-configure 成功。logs/build-default.log 留有基线已有的 WindowsBase 警告。logs/dual-default.log、dual-default 记录双顺序同进程读回，logs/results-default.json 记录两端 TestShaderObjects、TestShaderVersions、TestNestedShaderBindings、TestCSharpStructuredBuffer 和 TestCSharpTextureSampling 共 10 项通过。生命周期门控证据使用开启探针时的 r1 运行。

## 八项集成复核补充 r2

执行复审对照 1c6fad5 至 e82e836 的 82 项任务和 12 份规格，发现网页把 SetParam 的快照误写在 Rast。更正后复核通过，logs/project_shader_parameters-batch.log 重新编译两语言示例成功。实现复审发现裸句柄可跳过归属验证，以及部分提交时保留的外部缓冲可间接延长未提交的库代际。两项经代码核对成立。

补充前审 A、B 独立核查并通过 r2。两端共存时由接收方各自创建图，保留 warm 绘制对应的 typed buffer 和相同字节，另用有读回用途的普通缓冲和 1×1 纹理。分别测两种 copy 上传、清屏、Finalize、读回和 v2mesh 的 camera 原始绑定。保持数据有效至完成，正例等完成，负例只换资源归属，图必须 Validation 且无提交、掩码和点，读回必须空 token，旧绑定须明确拒绝所有者。按评审意见纹理带 sampled 用途，普通缓冲 1×64，typed 不要求读回。顶点、索引、窗口、外部纹理复制及旧无布局纹理另核查代码路径。

S9 × S11 保留原有共享 vertices 和部分提交门控，在同一个异步批次加一条 Tail 独享 9 个 float 类型化缓冲的派发，不另排上传。核实冻结绑定确实指向该缓冲，局部强引用离开作用域后再执行。原有前缀 pending 时未提交代际及两份尾部快照都应过期。外部缓冲本体仍由后端统一保护到安全清理，记录它的弱引用用于区分代际与物理资源寿命，清理后核实释放。

## 补充修复与核查

公开句柄统一检查后端所有者，两端在图执行、读回及旧库绑定的后端转换前验证。补充旧路径数组下标保护。类型化缓冲保留布局元数据，用弱引用识别库版本，录制及提交的程序和快照仍按原规则保活。手册另明确旧图的首次选代与批量 float4x4 的行向量转换。

logs/build-batch.log 记录带探针及 --render-fixtures 的成功构建。Tools/check_multi_backend_parameters.py --results out/s13/dual-batch 保留两种顺序。每个进程双端各 8 组正反图检查，原始缓冲与图像两种上传、清屏和 Finalize 本端完成，异端 Validation 且无提交。普通缓冲和纹理本端读回正确，异端空 token，真实 v2mesh 两端拒绝异端相机。原两语言换代及释放读回保留。logs/results-batchpart.json 与 results-batchsync.json 对应 TestShaderPartial 两端 deferred 和 Vulkan CASCADED_SNAPSHOT_SYNC=1，三次均在 direct=1 compute=0 pending=true 时看到 tailVersionExpired=true、typedSnapshotExpired=true、allocationRetained=true。底层缓冲在后端安全清理后过期。

新增 ShaderStruct.h 所有者判断后，对照 e82e836 的 301 项清单，唯一差异是 graphics_backend__ShaderStruct.binding-model.json 内 location 的行号。逐处对比新旧头中方法对应的源码行，把 JSON 位置还原后与 e82e836 登记的 94698ca9f5de59ebc255c42ca13e3d957acf2ebc44845c6e9bd248098565d2d2 逐字节摘要一致，复原件在 logs/ShaderStruct-e82e836.json。仅更新该行至 5b23a7f93d254eab6c865c27db29f2b0e5b66d65c806459056190de1a1afa463。汇总指纹、锁与全部桥无变化，原始旧锚不变。再次运行 check_binding_baseline.py 正常核对及 --self-test 均通过。

两名整批独立复审者均已复核补丁及新证据并支持交付。执行复审覆盖 82 项任务、12 份规格、原始独立报告和实物，未发现放宽判据。实现复审按两端调用链核对归属检查和弱代际，确认两项关闭。两次启动各自包含两端，累计 32 组原始句柄图正反对照及 144 个着色结果像素。顶点、索引、窗口、外部复制和无布局旧纹理的异端保护仅作静态复核。两次复审均只读。

logs/results-batch.json 的 22 项各启两端共 44 项通过。graph-normal-batch、graph-managed-batch 分别验证生成图和纯 C# 工程，viewport-batch 共 24 份报告，logs/compare-batch.log 的 12 帧与迁移前相同。独立对账全部 22 张 PNG 逐字节一致。logs/editor-vulkan-batch.log、editor-d3d12-batch.log 各 14 例通过，原始输出 tmp/shader-editor-vulkan-8c53g4s4 和 tmp/shader-editor-d3d12-gkpbowat。logs/project_shader_parameters-final.log 确认修订后的手册示例仍通过 Slang、C#、C++ 及清单编译验证。

最终恢复 CA_SHADER_LIFETIME_PROBES=OFF。logs/configure-final.log、logs/build-final.log 对应常规 build.bat --with-tracy --offline-fetch --no-configure，结果 BUILD SUCCESSFUL。dual-final 两种顺序通过，logs/results-final.json 中 TestShaderObjects、TestShaderVersions、TestNestedShaderBindings、TestCSharpStructuredBuffer、TestCSharpTextureSampling、TestExternalTextureTransfer、TestGraphTransfers 两端共 14 项通过。未将关闭探针的结果用作在途门控证据。
