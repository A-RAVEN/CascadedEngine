# 执行记录

基线 d8c2a20，目标 12-21 01:00（北京时间）。本地证据目录 out/mat/11/。

d3plan 与 d3criteria 的前审意见均已核实。采纳按能力分开未知嵌套与恢复样本，显式旧新版表，源与产物同根及分根均在发布前验证。保留相机 v3，v4 数组在网格的提前返回之前读。文档和渲染锁不能反向获取。真实编辑器从已有位置控件检查草稿，GameInputTests 直接核对未保存组件与三种快照路径，分别验证退出与切换时的弱引用。

两位审查者复核同意定稿。为区分内存和磁盘，补充仅内存中存在组件的候选冲突检查。严格校验通过。

完成实体值、v4、场景与候选绑定及网页用法说明。GameInputTests 的 storage2 和 storage3 均通过，后者补查 v4 同 ID 实体在读写两端拒绝且旧文件不变，落实每个 UUID 唯一值约束。首轮 build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 成功。python -B Tools/check_game_modules.py --backend vulkan --build-dir out/build/x64-relWithDebugInfo --components --scene-components 通过，见 logs/host.log 与 tmp/game-modules-editor-vulkan-qupr8424。两个后端 TestReferencedSceneMeshes 通过。TestCSharpScene 未注册在 quiet 套件，首次按 quiet 启动被拒绝，不计为通过，改用默认的桌面测试入口。

build2 成功，原有脚本热重载 reload 通过，保留文档读数 15,1,73,False,0。scene2vulkan 与 scene2d3d12 的 report.json 均失败于 state1.pass 期望 2 实得 1。检查 d8c2a20 及更早的 e82e836，Mesh3D 的 AddView 已在单个 pass 内记录多个按实体索引绘制的批次，宿主独立呈现。旧断言沿用两次非索引绘制的图形状。停止这一项验收，交两位前审复核针对既有契约的修订，再重跑两后端。

两名审查者均支持保留原测试目标并修正过时的图形状。采纳直接核验独立宿主图和唯一有效后台缓冲的建议，防止仅从目标类别或工程图附件猜测呈现。直接查两批索引绑定和绘制，不以像素单独代替图检查。build2 对应的 host2（tmp/game-modules-editor-vulkan-nqah02fm）、mesh2vulkan 和 mesh2d3d12 通过。

修订后 logs/build3.log 以 BUILD SUCCESSFUL 结束。GPUBackendTester --test TestCSharpScene --backend vulkan 或 d3d12 --headless 10 --report report.json，见 scene3vulkan、scene3d3d12 的 report.json 和 test_output。两端新建与重开均通过实际图形状、红蓝像素、生命周期、坏路径、注销断言。TestReferencedSceneMeshes 同参数加 --suite quiet。前述 reload 对应 CASCADED_RELOAD_ACCEPTANCE=1 的 TestEditorAgentControl Vulkan，121321ms。storage3 的独立托管测试使用 dotnet build Test/GameInputTests/GameInputTests.csproj -c Debug --artifacts-path out/mat/11/managed，绑定目录指向 x64-relWithDebugInfo 的 codegen/bindings。

d3post 复审确认真实场景、回滚、图断言、旧版本回收与封装。确认 UUID 文本变体可绕过原比较，改为 v4 读写均按可解析的 Guid 值查重、保持原文输出，补测大写、无连字符、完全相同和冲突时原文件不变。按建议补充脚本版本活跃期间新建的资产与实例在 Shutdown、GC 后还能独立读取，修订网页的缺包查看示例。storage5、build4、scene4vulkan、scene4d3d12、mesh4vulkan、mesh4d3d12 均通过。

d3post 复核三处改动和最终直接证据，支持归档。主审另核对 host4 通过（tmp/game-modules-editor-vulkan-hwrj20nc），真实编辑器再验缺包、精确数字、保存、候选回滚、修复与回收。
