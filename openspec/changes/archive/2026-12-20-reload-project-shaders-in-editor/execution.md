
# S18 执行记录

基线 e45231e，截止北京时间 23:30。两位独立前审查到启动导入与脚本加载分离、旧的编辑器验收会复制已有生成文件、历史库默认跳过、跨提交读取可能误判。已核对当前 PC 两端样本、生成器、编辑入口、脚本和渲染契约，采纳在 design r1。

r1 复核双方通过。补录取证前提，TestShaderVersions 使用 -DCA_SHADER_LIFETIME_PROBES=ON 的宿主和两端 DLL，逐端核对 pending=1 mask=3 alive=1 timeout=0、released after completion、retired mask=0 后恢复原 OFF 配置。原 GameScriptCompiler 监听内容与工程 C#，防抖 250ms，dotnet --no-incremental 及项目资源生成器，试玩或任务未结束则推迟 Reload。原 TestEditorAgentControl 预加载 DLL 并独立导入 Project，未配置清单的工程按名解析内置或项目库。Mesh3D 每次录制检查生成绑定和库代际，按代际隔离参数缓冲。原 EditorService 在 ImGui 壳启动后才创建编译器。

启用探针后构建 CSharpHost、D3D12RenderBackend、VulkanRenderBackend、GPUBackendTester。首次 tester 构建与 S16 回归重叠，复制占用中的 Slang DLL 失败（ninja-tester1.log），回归结束后串行重建成功（ninja-tester2.log）。S16 logs/project_shader_parameters-r1.log 全部通过。

python -B Tools/check_multi_backend_parameters.py --results out/s18/dual-r1，两种次序均通过，见 dual-r1 和 logs/dual-r1.log。执行 python out/s12/regress.py 18 lifetime1 TestShaderVersions TestShaderLibraryMounts，见 logs/results-lifetime1.json 及同名 detail。开启 CA_SHADER_LIFETIME_PROBES 后两种次序分别记录两端 pending=true mask=3 alive=true timeout=false，完成后 released after completion 且 retired mask=0。新测试走批次，旧寿命探针独立验证完成点。

直接由 dotnet 启动 DLL 时，缺 SDK 用例仍从宿主目录找到了 dotnet，实际 PowerShell 子命令失败，旧断言未通过（input-r2）。按历史入口使用 GameInputTests.exe --script-compiler，input-r3 通过，含真实后代进程终止、无清单构建、锁住第二件时部分写入回滚、回调期间用户编辑及下次自动编译、关闭后候选废弃。持续会话 r1 在 tmp/shader-live-vulkan-f5c59yp6/editor.json 提前发送 Console 请求，帧宿主未就绪。增加原有 CASCADED_AGENT_READY 握手。

编译器从工程配置和实际依赖（含未找到的候选路径）派生监听范围，工具公开成功与失败报告。候选源叠加到工程的 GameContentRoot，沿用工程引用、生成器和编译设置。所有者快照在每次异步请求前取得。脚本和库提交在 RenderGate 及场景事务内联合完成。失败会先释放原生锁再退役候选。原生批次拥有预览和锁，宿主以小型内部互操作层持有批次，生成绑定不暴露事务地址。公开的只读 LayoutKey 取自既有参数块。控制台过滤构建工具噪声并将候选 C# 路径指回工程。

dotnet build Test/GameInputTests/GameInputTests.csproj -c Debug --artifacts-path out/s18/managed -p:CascadedBindingDir=E:/Projects/CascadedEngine/out/build/x64-relWithDebugInfo/codegen/bindings -p:NuGetAudit=false，随后 out/s18/managed/bin/GameInputTests/debug/GameInputTests.exe --script-compiler。logs/input-r5.log 包含新增的编译过程中删文件再恢复、失效重排与锁冲突文件路径判据。网页 docs/design.html 的 editor-reload、renderer-reload、shader-reload 和 mesh3d-parameters 更新。HTMLParser 核对 133 个唯一 id、131 个链接，未见失效锚点或源码与 Markdown 链接。

首次完整持续会话命令为 python -B Tools/check_shader_reload.py --backend <vulkan|d3d12> --bin out/build/x64-relWithDebugInfo/bin，随后 python -B Tools/check_shader_restart.py <workspace> 同参数。Vulkan r2 实物 tmp/shader-live-vulkan-77id50ho，D3D12 r3 实物 tmp/shader-live-d3d12-g69nz8vi。每次先运行单个持续会话，逐帧表、编辑器读数、各阶段原始纹理与 UI PNG、库摘要和激活实例保存在 live-output。颜色变更和独立头文件变更没有重编脚本。仅启用原生头、缺头/缺清单与单独恢复、双清单新增字段、仅改脚本赋值和四次错误修复均通过。连续保存旧候选未发布，试玩期间旧预览和游戏为红色，停止后切换，再次试玩均为黄色，未保存位置、相机与选中对象保留。重启另起进程，使用原始引导 DLL 参数与损坏的源码，project/test_output 中新实例仍匹配上次提交的 MVID、库摘要及黄色读回。

生命周期取证后恢复 -DCA_SHADER_LIFETIME_PROBES=OFF，build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 合计 260.6 秒，logs/build-r4.log 记录 BUILD SUCCESSFUL。重新跑 Tools/check_multi_backend_parameters.py --results out/s18/dual-r4 与 python out/s12/regress.py 18 r4 TestShaderLibraryMounts TestCSharpImporter，双端通过。无清单实际按名创建 Paint、Output 及绘制与计算读回由 TestShaderLibraryMounts 验证。CASCADED_RELOAD_ACCEPTANCE=1 下 GPUBackendTester.exe --test TestEditorAgentControl --backend <vulkan|d3d12> --headless 10 --report report.json，工作目录为 out/s18/old-<后端>-r4。两端原始断言均通过，时长 127571 和 134941 ms，日志均有 retained document: 15,1,73,False,0。

运行 python -B Tools/check_viewport_lifecycle.py --case editor --build out/build/x64-relWithDebugInfo --results out/s18/viewport-r4，两端无清单 TwoPass2D 持续编辑、脚本激活、注册拒绝回滚、移除视口注册均通过。运行 python -B Tools/check_shader_editor.py --backend <vulkan|d3d12> --bin out/build/x64-relWithDebugInfo/bin --legacy-dir Test/ShaderParameters/Legacy/v1/assets --v2-dir Test/ShaderParameters/Legacy/v2mesh/assets，logs/legacy-<后端>-r4.log 每端 14 项，包括 v2-layout、v2-drift、legacy-layout。完整证据在 tmp/shader-editor-vulkan-z8cx8_qx 和 tmp/shader-editor-d3d12-knvj17v8。

常规构建 r4 重跑，Vulkan 在 tmp/shader-live-vulkan-fysur4w9 通过。D3D12 在 tmp/shader-live-d3d12-5kjtzrkv 第 1522 帧读取到上帧面板计数，E_LIVE ready-restored，保持失败结论。实际帧的绘制身份和退场读数均存在，活动期间缺该帧面板块。原 ImGuiEditorShell.WriteBlock 吞掉所有写入异常，无法由现存材料确认具体 IO 原因。现在仅在打开文件出现 Windows 共享冲突时有限重试，不重放写入，记录 I/O 错误；原逐帧、像素与脚本判据全部保留，额外核对面板帧号和宿主帧号完全相同。

r5 build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 再次成功，logs/build-r5.log。全新工作目录、同一持续会话和随后重启的完整命令同上，见 logs/{live,restart}-<后端>-r5.log。tmp/shader-live-d3d12-ynj3leg_ PID 48852 共 1767 条，tmp/shader-live-vulkan-nib80hrs PID 49484 共 3456 条。各覆盖 24 个阶段和 14 个已激活组合。独立重读 live-output/shader-frames.tsv 核对 PID、根、每个活动编号唯一的库代际/摘要和程序集/对象身份，每条 Preview 和存在的 Game 对应该组身份。派生表为 logs/live-<后端>-r5.summary.json。两端均严格逐帧通过，破坏源文件后重启的实例令牌改变，DLL MVID 与库摘要配套保持。

交付复审 s18post 核实 r5 逐帧和原始 PNG、生命周期与旧回归，发现三处阻断。修订 r1.1 与 r1.2 均经 s18a、s18b 独立前审通过。采纳意见，场景采用已存在文件的同卷原子覆盖，过期必须带工具输入漂移原因。另核对嵌套实际目录和关闭清理，回执在文件还原后判别并配同摘要对照，MSBuild 测试信号位于监听范围外，检查中间程序集常量、激活全序列和重编次数，排除初始红色假通过。

交付复审修复后，logs/strict-r12.log 严格校验通过。logs/input-r6.log 实测版本 1 与 3 激活 red，中间版本 2 实际编译 blue 后作废。恢复后的 .slang 接受匹配回执，拒绝不同摘要。连续 21 次只改场景，工具报告 input changed during shader build, retry，版本 2 作废，版本 3 自动成功，dotnet 保持 1 次。原有脚本、锁定回滚、并发编辑和关闭测试均通过。配置按捕获摘要复核，清单解析消费快照并把清单摘要纳入回执，后两项的 A→B→A 路径为代码核对。运行 Tools/check_project_shader_parameters.py --bin out/build/x64-relWithDebugInfo/bin，logs/project_shader_parameters-r6.log 通过。运行 S17 同一条 Tools/check_shader_cache_integration.py 命令，输出改为 out/s17/integration-s18r7，logs/integration-s18r7.log 通过。

首次使用嵌套临时根，r6 两端在原生 Shader 产物创建目录失败，D3D12 的错误是路径过长，Vulkan 提示找不到路径。见 tmp/shader-live-d3d12-cnmxy0_6 和 tmp/shader-live-vulkan-3p72lrk9 的 editor.json。将工程外专用构建工作区的随机目录名缩短。r7 整机构建 54.3 秒成功。手册记录历史版本留存，logs/manual.log 校验 133 个唯一锚点和 131 处链接。

r7 同一条持续会话与重启命令，见 logs/{live,restart}-<后端>-r7.log 及 summary.json。tmp/shader-live-d3d12-6rp19xmc PID 24024、1814 条，tmp/shader-live-vulkan-9zemiq4e PID 40664、3503 条。每端 24 阶段、14 组配套版本，重启 PID 42212、45916。各 9 条 MSBuild 原始路径记录在 project/workspaces.txt，工程内 tmp、工程外候选和关闭后清理均验证。s18post 复核了两端逐帧、像素、三件哈希及前述修复。S17 集成日志绝对仓库相对位置为 out/s17/logs/integration-s18r7.log。

复核追加清单解析早期失败未进入报告一项。r1.3 经 s18a、s18b 独立前审通过，logs/strict-r13.log。为排除空报告、参数错误和其它输入冲突假通过，两个用例分别在破坏清单前调用 Capture、ShaderArguments，对应清单必须已登记，恢复后先 Matches 并消费匹配对照。原始事件必须包含目标绝对路径，缺失标记为空串，实际异常指向同一路径，稳定错误不能一律标记为过期。

在原程序集上用最终 Python 工具验证。logs/input-r8.log 的 --script-compiler 真实无效 JSON 摘要为 021fb596…，缺失时明确空串，恢复后均被识别为过期。red/blue/red、33 次场景写入、写回和关闭回归通过。旧脚本 CASCADED_RELOAD_ACCEPTANCE=1 同命令重跑，out/s18/old-vulkan-r7、old-d3d12-r7 下的报告分别为 117327、130962 ms，文档保持原断言。

最终 r8，真实两端持续会话、随后重启和 S16 回归命令同上，见 out/s18/logs/{live,restart}-<后端>-r8.log、live-<后端>-r8.summary.json、project_shader_parameters-r8.log。tmp/shader-live-d3d12-ds_eh949 PID 47440、1919 条，tmp/shader-live-vulkan-h70rmw72 PID 52404、3465 条。每端均 24 阶段、14 组配套版本，嵌套 tmp、工作区清理、错误诊断与重启均通过。验收覆盖单编辑器分别运行各 API、同一原生宿主两端项目库联合提交。未声称两个编辑器并行编辑同一工程或托管双端联合重启。保留已提交版本，未实现历史版本自动回收。

独立交付复审 s18post 复核 r1.3、旧脚本 r7、最终 r8 每端 49 张图及逐帧组合、重启三件摘要、旧图和寿命证据。前三处阻断与追加清单问题均解除，支持归档。

## 整批复审补充

实现复审发现 RenderGallery 离线使用 Material 和 Sprite 参数生成，但缺少编辑器登记。核对 build.py、真实游戏工程、清单和调用点后确认。补充实验已由 s18a、s18b 独立前审通过。GameInputTests 只复制实际示例工程、配置和内容，用 GameScriptCompiler 两目标发布。首次成功后给材质新增实际读取的 float4 并同步修改 C# 调用，不手动生成或重扫。每次等待上限 90 秒。采纳两份意见，以 Publish 后活动版本和真实 DLL 的 Surface 字段、偏移、步长 32 到 48、构造参数、Sprite 保留及两库各自摘要和侧车为判据。仅验证构建发布，Vector4.One 不用于证明画面变化，原 Mesh3D 及原生双端宿主验收保持。

运行 GameInputTests.exe --script-compiler，out/s18/logs/input-r9.log 证实 RenderGallery 两次发布，Surface 步长 32 → 48，保留 Sprite，两端库与生成程序集均已换代。

整批原生编译器调整后用相同命令重新执行持续会话和重启。out/s18/logs/{live,restart}-<后端>-batch1.log 与 live-<后端>-batch1.summary.json。tmp/shader-live-d3d12-g1q2kekp PID 14684 共 1705 条，tmp/shader-live-vulkan-e5xj9ja0 PID 40476 共 3547 条。两端各 24 阶段、14 种组合，重启均使用原发布记录且工作目录已清理。

整批复核发现回滚在检查与删除或覆盖之间还有空隙。改为先移走对象，再检查实际移走的文件，仅以无覆盖操作放回。s18a、s18b 补充前审通过。Python 独立目标，原有和缺失 × 回滚前和实际移空后原子保存。C# 真实 ProjectPublication 发布，原有和缺失两种 commit 内原子保存。区分初始、候选、用户三种内容，确认已安装，匹配指定异常实例、用户保存时的字节和修改时间、完整目录。移空注入只在 Python 运行，C# 无覆盖移动和 IO 错误保留副本为代码核对。

out/s18/logs/input-batch2.log 提交前保存生成目标的两种初态均成功保留。锁定清单、RenderGallery 和原回归保持。build-batch2.log 成功。tmp/shader-live-d3d12-tdt58g7k PID 28788 共 1694 条及重启通过。Vulkan tmp/shader-live-vulkan-cqmej6o0 第 1432 帧未通过。此次 project/test_output/TestEditorAgentControl.log 明确记录 Editor readings frame 1432 文件被占用，面板读取到 1431。无法从日志断定占用者。将编辑器服务、CEF 和 ImGui 的同一文件追加共用互斥，外部共享冲突仅有限重试打开，不重放写操作。逐帧强制一致性判据不变。

最终 batch3 使用 build.bat --with-tracy --offline-fetch --no-configure --render-fixtures，39.2 秒成功。按原命令执行持续会话和重启。out/s18/logs/{live,restart}-<后端>-batch3.log、live-<后端>-batch3.summary.json。tmp/shader-live-vulkan-uctx46aq PID 53600 共 3505 条，tmp/shader-live-d3d12-84d5qaz1 PID 46180 共 1610 条。各 24 阶段、14 组版本，逐帧判据未改，重启读回和关闭清理通过。互斥仅协调正常托管侧写入，不排除外部进程对诊断文件的竞争。

整批执行验收和实现回归两名新复审者独立核对 5db14d9 起的五项交付，复核全部追加修订及最终实物后均通过，无遗留阻断。复算两端逐帧组合、每端 49 张会话图与 2 张重启图、实际重启 PID 31636 和 48812、发布摘要和清理。未发现削弱原断言或绕过模块所有者。S17 实际切换的编译器是 DXC，Slang 身份按代码与报告核查。原失败日志保留。
