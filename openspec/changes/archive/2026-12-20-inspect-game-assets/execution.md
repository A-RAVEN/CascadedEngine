# 执行记录

基线 edf62e7，目标 12-21 03:15（北京时间）。本地证据目录 out/mat/5/。

a2plan、a2criteria 前审。核实原协议选择不登记、CEF 同路径早退、实体已选时再次点击、旧测试 Gold 和 Grass 类型不同且 Load 会替换登记、普通 SaveAll 写回和滚动预览风险。修订设计、规格和任务，区分真实句柄与对象，双目标回滚、非法输入和 UI 取证。前置条件为本机现有 CEF、Vulkan、脚本与绑定工具链，不需任何登录。

两名审查者独立复核通过，OpenSpec 严格校验有效。

字段生成、原生按登记代次控制批量序列化、Inspector、单文档写回及网页说明已落地。审计 audit 185 项通过，methods 方法锁只增加四个槽位。codecs0 为旧套件，扩展后的 codecs1 通过向量、负例、嵌套、跨包和无反射断言。bindings 和 bindings2 先后发现共享 ColorValue 未登记及 ColorEdit 托管表面缺失。核实生成调用表包含该方法但表面层只接受 const& 的镜像；新增共享值四分量判据并让值传递的镜像也生成公开方法，排除可写引用、指针。bindings3 生成物已出现 ColorEdit(string, ColorValue, bool)。

bindings3 构建成功。首轮 codecHost、input、reload1 通过，真实 TestEditorAgentControl 用 CEF DOM 选择、ImGui 输入、双文件根与 Win32 共享锁，216005 ms。旧句柄保持，已回滚 1 项并解锁重试，15,1,73,False,0。首轮截图显示窄栏截断长诊断，新增通用换行和长标签布局、试玩只读值。audit2 186 项，methods2 只增 1 个槽。复核发现显式 Load 可能挤掉已有预览，已在资产所有者阻止替换并补宿主回归。

build2 最终 build.bat --with-tracy --offline-fetch --no-configure --render-fixtures，BUILD SUCCESSFUL，223.0s。codecs3 运行 python -B Tools/check_asset_codecs.py，禁反射往返和诊断通过；input2 独立构建运行 GameInputTests 通过。GPUBackendTester --backend vulkan --headless 10 --test <名称> --report report.json 依次通过 TestGeneratedAssetCodecs (codecHost2，显式 Load 受保护)、TestEditorAssetBrowser (browser)、TestCefWebPanel (cef)、TestImGuiBinding (imgui)、TestCSharpAssets (csharp)。reload2 已对照 179 像素宽 Inspector 截图，范围、只读错误和回滚诊断可读。

CASCADED_RELOAD_ACCEPTANCE=1 的 TestEditorAgentControl (reload2) 152097 ms，通过，保留 15,1,73,False,0 与旧上下文和句柄断言。真实点击来自 CEF 页面 DOM，ImGui 经窗口事件输入，独立脚本读数 91,88,72 → 失败后仍 91,88,72 → 仅存第一份及放弃第二份后 91,27,72。截图与原日志在 reload2/test_output。Tools/check_game_modules.py --backend vulkan --build-dir out/build/x64-relWithDebugInfo --component-inspector (scene) 实测通过，同版控件继续支持 UUID 隔离、增删、重载和试玩，tmp/game-modules-editor-vulkan-_iqvkpsw。未发现 GPU 校验错误。

a2post 首审暂缓归档。确认无菜单独立后缀未分派，协议先新增可选 extensions，按声明生成可选后缀，独立于创建菜单。补 csharp-resource-registry MODIFIED，保留普通登记契约及原场景，明确接管仅按实际登记代次生效。a2plan 和 a2criteria 同意增量验证，均建议确认拒绝后无文件与登记，归还后两项不同值真实写回，旧代次拒绝后核实新登记仍写出，均采纳。换代测试放在独立 TestGeneratedAssetCodecs，避免破坏编辑器重载中未保存的状态。面板关闭三选已覆盖，程序退出时未引入专门的退出拦截，不将其当作已测。

增量 build3 同上命令构建成功 93.1s，codecHost3 463 ms，原句柄重新解析后改两个登记并核对两产物和独立源，旧代 3 无法禁用新代 7，覆写哨兵后读出真实 ordinary-again.mesh。browser3、cef3 及 reload3 (142246 ms) 均通过，实际 CEF 无菜单选择 .notes，33→48，双根落盘，伪造新建拒绝且无残留。保留原有断言及 15,1,73,False,0。已看 inspect-no-menu 截图，手册说明退出与文档关闭差别。

a2post 复核通过，已核对无菜单独立后缀的两根文件、拒绝创建无残留，以及接管、归还和跨代次写回和增量报告，支持归档。

## 跨项复审补正

整批复审及补测前审详见 MAT-05 同日记录。原生登记在显式接管期间于独占锁内拒绝释放，重导入报告具体路径，脚本事务期间不能转移写入权。归还后允许同对象重挂，代次照常递增。放弃编辑时若文件已变化，核对登记、内存、类型及源的序列化结果和产物，确认配套后发布外部值，再归还写入权。对内存或文件分歧保留现场。网页补充处理办法。

使用 out/mat/9/logs/review-build.log 构建（build.bat --with-tracy --offline-fetch --no-configure --render-fixtures，304.5s，BUILD SUCCESSFUL），review-audit 对账 191 项无问题，review-input 为 GameInputTests --script-compiler 通过。GPUBackendTester --test 用 TestGeneratedAssetCodecs、TestCSharpImporter、TestCSharpAssets 各运行 --backend vulkan 和 d3d12，均 --headless 10 --report report.json。分别见 out/mat/9 下 codec、import、assets 加 -vulkan-r1 或 -d3d12-r1 的独立目录。耗时依次 368/282、465/613、210/201ms，六项通过。日志确认两端均保护登记 3，回滚后普通资产写出，归还后 3→8，重导入拒绝后恢复 2→5，草稿释放拒绝、内存分歧及合法双文件分歧保留，重开前原句柄取得外部值，重开后修改及撤销成功。
