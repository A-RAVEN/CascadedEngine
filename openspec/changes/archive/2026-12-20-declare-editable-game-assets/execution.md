# 执行记录

基线 f23ab18，目标 12-21 01:00（北京时间）。本地证据目录 out/mat/4/。

前审 a1plan 与 a1criteria 独立核对用户意图、现有入口与误判风险。采纳目录代次和选择序号分离、先验登记再读盘、临时工程声明、真实过滤及分阶段故障检查。TestEditorAgentControl 使用带项目脚本的重载夹具，TestEditorAssetBrowser 核对未启用。Inspector 写入和拖放各有后续 change。按两个意见修订 design 和 tasks，保留原始场景回归。

两位审查者复核后均同意定稿。openspec validate declare-editable-game-assets --strict 通过。

用户授权接手 3D-02～04。插入本项与 ASSET-02 之间，本项目标提前至 12-20 23:15。

协议先改 PROTOCOL.md，再改两端。npm.cmd run build 通过（web.log）。check_asset_codecs.py 首次将独立 WebCanvas 实验错误码也算进编辑协议，修正为按第 3 节解析后，codec2.log 通过，含 12 命令、12 错误、3 事件、跨程序集冲突和旧更名回归。GameInputTests 的 txn.log 暴露 Windows 移动冲突错误缺少路径，补上目标和已完成数后 txn2.log 证实第二次独占移动失败时已完成 1 项，源撤销且原产物不动。发布委托在两文件均可读时抛错，随后两文件均撤销、重试成功。这一条是事务层的发布异常夹具。

build.log 显示 BUILD SUCCESSFUL。browser 和 cef 的独立 Vulkan 进程通过，reload 首次停在第 629 号请求。检查 report.json 发现测试 JSON 转义遗漏了原始制表符，修正测试工具对控制字符的编码。列表分类改为只解析头，避免触发游戏代码。codec3、txn3 回归通过，build2 重新全量验证。reload2 已确认三种菜单选中与登记，但人工核查 asset-*.png 发现窄屏 CSS 隐藏图标且详情为未知扩展名，继续修正显示并增加可见性与详情断言。

reload2 154268 ms 通过。窄面板改为两行并核对可见矩形和详情。web2、build3（.\build.bat --with-tracy --offline-fetch --no-configure --render-fixtures，BUILD SUCCESSFUL）、browser3 2181 ms、cef3 9023 ms 通过。reload3/test_output 的 asset-Gold、asset-Grass、asset-World 三张 PNG 经目视确认分类和选中均可见，网页使用了实际 Grass 截图。

独立工作目录 GPUBackendTester.exe --test 对应 TestEditorAssetBrowser、TestCefWebPanel、TestEditorAgentControl，均 --backend vulkan --headless 10 --report report.json。最后一项设置 CASCADED_RELOAD_ACCEPTANCE=1，reload3 142553 ms 通过。CEF 目录 contextmenu 与表单由 page-eval 触发，核对三组文件字节、实际登记后再 Load，读数为 31,17,64,73,31。10 次拒绝含过期序列、错版本和换代，保留场景、原生输入、旧上下文回收 15,1,73,False,0 和资产句柄回退检查。

后审 a1post 发现手动构造七参描述可绕过生成器的后缀校验。核实后提取 AssetMenuContract，生成器与运行时各编入相同的纯校验逻辑，运行时仍不引用分析器。新增直接登记空后缀、保留格式、路径与非法菜单的反例。codec4、txn4 通过，拒绝前后 MenuSnapshot 代次和各项相同，未留下新登记。

build4、browser4、cef4 通过。reload4 在 119517 ms 以 E_RELOAD_FINAL 失败。脚本读数仍为 15,1,73,False,0，scene_dirty=1，未进入末次截图。原始逐帧记录中场景始终为 3 个实体，选择从 755a2566 开头的首实体变为 40834f50、b43dfdca、755a2566 再循环，最后在 40834f50。未见此段新的场景命令，无法由此认定点击来自何处。为减少桌面干扰，将现有模块测试的窗口激活保护同样用于 headless 重载，保留全部输入路径与选择、脏状态、图像判据，并补全失败诊断。

补充复核。codec4 的手写反例包括 Bad//Menu（Tools/check_asset_codecs.py 的生成测试程序），txn4 单独对四种非法后缀核对快照不变。reload4 的三实体仅指 editorCamera 建好相机后的重载阶段。期间窗口尺寸从 720×480 变化到 1579×888，未将现场变化归因于特定人员或程序。

build5 成功，reload5 保留了原选择、预览及脚本检查，但持续限制窗口激活使随后游戏窗口的首个 W 事件得到 0,0,0，未达到 1,1,0。按复核风险在独立窗口输入阶段开始前解除保护，不改 SetFocus、按键、丢失焦点及任何原断言。

build6.log 为 BUILD SUCCESSFUL，reload6/report.json 为 154501 ms pass。按原断言核对脚本累计 15、存活 1、值 73、失败登记 False、待领取 0，回退和重登均通过。UI 选中、预览一致、原生窗口输入及重开通过。右键菜单和表单由真实 CEF DOM 事件驱动，未将其视作物理鼠标端到端覆盖。

a1post 复审确认最终构建及 reload6 等证据、10 次拒绝、重载前后预览一致，未放宽输入断言，支持归档。
