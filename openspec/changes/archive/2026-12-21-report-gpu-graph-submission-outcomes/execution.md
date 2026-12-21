# 执行记录

2026-12-21 UTC+8，基线 e0c16b1。原目标 19:00 已超期，19:32 开始前审，调整 B 至 21:00、C 22:00、GM-01 23:45、D 12-22 01:00，预留 45 分钟总复审。A 的万对象构批回退待 C 分离查找成本。

b_subject 与 b_plan 独立指出共享改单个材质不等于单对象、拒绝批次可能被角色探针归到主图、早退会中断连续测试、部分写入后旧值缓存也有风险。修订 design 与任务明确可观测判据。旧同步适配器只按原契约核查。

双方复核修订通过。真实拒绝按零起序号 37 取像素，核一图多项写入及真实录制失败，脚本测试只在独立副本注入。

基线 O=out/batch7，B=out/build/x64-relWithDebugInfo。e0c16b1 普通版本执行 O/failure.py（审计原源、独立附件、等待打开），b-before.log 六个退出 0。before.json 的两端序号 34 拒绝仍 commit=1、35 重传 0，37 仍为白 10013449288087067395，红对照为 1647195949247568259。历史对照只用于验证问题。

C++ 公共方法调用一次 ExecuteGraphDeferred，复用 GraphSubmissionResult::Outcome。无跟踪后端原有 fallback 只执行一次并报告 Unknown，未捕获的后端异常同样不会被误认为安全拒绝。两端保留已接纳计数与完成点，真实信号在内部保活，设备丢失优先。使用 build.bat --update-methods 追加偏移 184，旧 ExecuteGraph 仍为 40，同源宿主调度器钩子。首轮 b-methods 被真实审计表阻止，已同步该项目沿用的审计表。b-methods2 提示三个新值类型需要加入共享登记，已固定 U8/U8/U32 和枚举值。

O/b-build2.log 的 build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 构建成功，绑定模型检查 53 接口、249 direct。三个字段偏移 0、1、4，C 形状大小 8。O/snapshot.py 调用 --parse-report（首次漏 -xc++，已使用 build.py 相同参数），b-snap2 揭示独立脚本把 detail::GraphRecordTransfer 归入 detail、未展开 using、对未绑定类误套指针例外，修正后 b-snap3 165 条零差异，原下界保留。附加尝试的反例因控制台编码出错未计入结论。

O/suite.py b1 native dual graph retry pressure view matv matd。b1-real 下每后端分别运行 TestGraphSubmissionFixture（前缀、信号、设备丢失为模拟）、TestOrdinaryGraphRetirement（常规分支）、TestGraphBindings、TestCSharpStructuredBuffer、TestCSharpTextureSampling。真实结果序列 3/0/1、1/0/0、2/8/0、5/10/0、3/0/1，均单次验证、idle 0。多笔中的末笔越界不污染先前读回，紧接的图可用。b1-dual 以两端分别为首选，进程内交错生成调用，成功后空图结果独立。b1-graphs 覆盖真实托管和原生录制。

Mesh3D 将新缓冲和被替换缓冲分开，提交成功后才发布 raw、typed、顶点与索引身份及成功计数。安全失败退回诊断，无法判断是否写入时使缓存失效并隔离该实例。O/b1-pressure（--objects 100）序号 71 和 72 只移动第一实体及复位，每次一条，移动和共享改色各 100，正常分支无样例等待，对照仅由副本插入。每端两组 105 次、哈希同为 18026442772195814419。O/b1-view 覆盖预览、游戏和恢复。旧同步绑定正常模式使用 --headless 10，确认 wait=1 和真实像素；未运行整套 Debug 专用故障注入。b1-matv、b1-matd 对应 tmp/mesh-materials-vulkan-l5rubi6c 和 tmp/mesh-materials-d3d12-80zny_xv，28 阶段 30 张截图均通过。网页手册补充独立上传示例，路线图待归档同步。启动后出现时段间隔，B 原目标及 21:00 调整已超期，22:38 更新目标为 B 23:00、C 次日 00:10、GM-01 02:10、D 03:40，整批复核另留 45 分钟。

b1-retry 首次把预热误算到 create，已改为预热仍用原场景，正式 105 次起点保持。b2-retry 中显式相机三种模式在 103 resize 发生实际透视矩阵变化，原脚本误期望为零。b_subject 与 b_plan 独立重审，依 SceneView.ViewProjection 的宽高比变化要求 103 严格一条，104 仍零。O/suite.py b3 retry 复跑双端 24 个进程通过，结果在 O/b3-retry/run-oqlr01jq。真实独立附件缺参的拒绝返回 Rejected/Validation/0，序号 34 无发布无依赖绘制，35 同实例重传 100，36 和 37 零更新，37 红 1647195949247568259 区别白 10013449288087067395。首批几何和相机拒绝后分别对照成功，Partial、Unknown、DeviceLost、Empty 为受控结果，保持新输入和恢复旧值都没有重复提交。b-build2 产物用于全部上述测试，后续只修订独立脚本和探针，脚本另以 dotnet build 编译项目副本。

b_final 独立后审核对 69 份记录后发现，被中断的 D3D12 提交范围可能将已入队后发生的异常误记为 Unknown，已有 TestShaderPartial 要求 Partial/Submit。已在 range.Submit 边界登记错误并保留已有 Wait、Signal 或 DeviceLost 等具体错误。另将重置失败的闲置命令列表移出池，避免同一坏列表无限重用，不把重置失败记为成功。未制造真实驱动 Close/Reset 失败。
启用 CA_SHADER_LIFETIME_PROBES 后，O/b-gates.log 和 O/b-gated-{0,1} 用 CASCADED_SNAPSHOT_SYNC=0/1 双端各自独立执行 TestShaderPartial。四次均为真实首笔入队后注入异常，status=4 error=1，direct=1 compute=0，已提交及有信号的掩码均 1。首批挂起、未提交尾部快照释放、首批完成和退休、隔离拒绝新工作均由原例核验。没有触发真实设备丢失。

22:56 普通版恢复探针 OFF 并完整重建 BUILD SUCCESSFUL。O/b-restore.log 和 b4-rc.json 记录修复后同批重跑全部 17 项（含每端 12 个拒绝/对照与 2 个压力进程），无跳过，全部通过。verification.json 已用 b4 真实原件替换前次清单，另列四个部分提交样本。材质编辑器新目录 tmp/mesh-materials-vulkan-djszflpl 和 tmp/mesh-materials-d3d12-mdiz924x。

b_final 已复核两项修正、四次部分提交及恢复普通构建后的 17 项回归，72 份证据散列匹配，支持归档。

## 整批复审补充

复审发现 Vulkan 既有图像上传会在无法取得暂存时跳过。B 细规格针对缓冲，提案还要求 Vulkan 必需上传无法录制时报告失败。为避免混合图的成功结果误导调用方，补充同一错误通道，保留现有图像格式布局、单页大小与设备等待策略。只为检测已知失败，不新增超页支持。准备上传源不得提前读取交换链图像。

前审 domain_subject 提醒同传输阶段两类列表的顺序不等于提交顺序。batch7_acceptance 确认需要核实真实超页原因，避免用无效目标代替。vulkaninfo 本机 RTX 4070 Laptop 的 maxImageDimension2D 为 32768。固定独立离屏 Vulkan 用例，在原有 TestGraphTransfers 之外单独执行。先用有效小图给缓冲和 RGBA8 纹理设初值并完整读回。再在同一传输阶段写不同缓冲值并上传 4096 × 4097 RGBA8，DataSize 用 GetImageByteSize，必须成功创建实际图像且命中 67,125,248 B 超过 67,108,864 B 的原有诊断。用 ExecuteGraphTracked，只调用一次，期望 Failed/Recording、无提交，原缓冲不变。另测正长空图像源 copy=false。最后以新值和有效小图混合提交，成功且完整读回两者。原有有效项与越界缓冲及部分提交由原回归保留。仅零提交要求旧值不变。测试使用独立目录，外部进程及内部报告均须通过，超页诊断只在该反例预期。

夹具初编译的 Windows 宏冲突已修正。GPUBackendTester.exe --backend vulkan --test TestImageUploadFailure --headless 1 --report report.json 在 out/batch7/img-old 复现了原有超页诊断之后仍为 Success/None/1 的错误，内外退出 1。图像源改在交换链获取前完成参数、图内持有范围和暂存分配检查，目标图像仍在录制阶段按实际句柄解析。无法取得目标或暂存时不送出命令，沿用既有隔离及错误通道。正式重建 final-build7.log 成功。img-after 复测同一输入和同一超页诊断，超页与空源均为 Failed/Recording/0，提交、信号和完成掩码为零，两次旧值与有效重试后缓冲及图像读回正确。原始用例日志散列、关键行和报告见 image-regression.json。未扩大单笔上限或推断其它格式支持。

修复后复跑 out/batch7/suite.py approved native TestCSharpResourceFactory dual graph retry view matv matd。approved-rc.json 中 18 项返回均为零。其中双端原生及 C# 夹具 12 个，另含双端参数、托管图、失败重试、视口和双端材质编辑器。24 个失败重试及对照进程各 105 帧，两个编辑器用例分别核对 28 阶段与 30 张 PNG。见 tmp/mesh-materials-vulkan-kvxsaqpl、tmp/mesh-materials-d3d12-yzxubk5l。此处验证已知不可录制分支，未针对任意格式的非零短源新增支持。

整批复审 batch7_acceptance 与 batch7_regression 分别检查执行验收和实现回归，复核了两项修订及普通版重跑结果。未发现验收降级或新增阻断项。历史关停崩溃的唯一根因及真实设备丢失未验证。
