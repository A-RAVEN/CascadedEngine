# 执行记录

基线 800b6e0，目标 12-21 08:00（北京时间）。本地证据目录 out/mat/9/。

m5plan 和 m5criteria 前审确认已有 OpenScope 不是副本、单字段赋值不能替代互斥写入、生成菜单旁路、内容根、失效重取与首帧取证问题。已按核对修订通用边界、测试准备及实际判据。

前审双方复核通过。统一植被缺省青色，玩法副本由品红改为青色，预期 1 绿、2 青，3 白、4 绿均不变。

MeshEcs=true 及普通工程分别构建成功，input 通过。build 89.9s BUILD SUCCESSFUL。首次 vulkan1 报 E_AUTHORING_DEFAULT，默认数据生成器按字段名字典序，AlbedoMap 排在 Metallic 前，测试误用声明顺序。已按 AssetGenerator 的排序规则修订默认 JSON 的逐字节预期和 UI 行位置。

修正预期后 vulkan2（tmp/mesh-materials-vulkan-le1himg7，45495ms）和 d3d1（tmp/mesh-materials-d3d12-ehn49l27，43727ms）均通过原 24 阶段及 26 张图。m5plan、m5criteria 复核追加反例通过。保留所有原断言，fixed 后原生层同对象同键释放重挂，核对非零登记代次变化、同域第一帧及后续诊断，显式修复再核对。独立 Version 场景只将 mesh.standard 置 v2，Empty 场景保留 Material:null 和黄色内联对照，验证实际快照和源。

mesh 复跑 python -B Tools/check_mesh_views.py --backend vulkan --build-dir out/build/x64-relWithDebugInfo 通过，tmp/mesh-views-vulkan-fh81euun 39587ms。gallery 运行 python -B Tools/check_render_gallery.py 通过，tmp/render-gallery/run-nh9e5k20，原 material 双端两种尺寸均只有一个通道差 1，三角形、纹理峰值 0，双顺序和双后端 Game/Preview 各 11 状态通过。真实编辑器图取自 vulkan2，保留原图。

build2 86.3s BUILD SUCCESSFUL。按设计运行 python -B Tools/check_mesh_materials.py --backend vulkan --build-dir out/build/x64-relWithDebugInfo （vulkan3，tmp/mesh-materials-vulkan-9k_0q1wc，47500ms）以及相同目录 --backend d3d12 （d3d2，tmp/mesh-materials-d3d12-byf1iwqw，50274ms）。各 28 阶段及 30 张画面通过，另有 Inspector 与 CEF 创建截图。两端 Ivory 原生登记 8→15 立即失效，新旧句柄区别及修复均通过。Version、Empty、Conflict 保留原文件，实际选中类型、错误和内联黄正确。见 editor.json、trace.txt 和 project/test_output 的 views.tsv、materials.tsv、disk、PNG 和日志。全目录未见图形验证错误。另行加跑原资产编辑与重载历史集成回归。

额外 history 以 CASCADED_HISTORY_ACCEPTANCE=1、CASCADED_RELOAD_ACCEPTANCE=1 运行原 TestEditorAgentControl --headless 10 --backend vulkan，235563ms 通过，依次核对 15,1,73,False,0、18,1、外部 53 恢复 44 和 19,1。m5post 复算两端通过，建议补充公开类型身份查询和 ECS 启动操作。采纳两项，Assets 公开泛型 IdFor<T>，场景只用公开方法。build.py 的 Mesh3D 渲染夹具平铺编译，故网页改为显式构建实际项目，启动及热重载保持同一 MeshEcs 值。

公开契约修正后 build3 完整构建 63.9s 成功。boot 实跑手册中环境变量及实际项目的 dotnet build，输出 GameScripts.dll 和 Cascaded.Ecs.dll，2 个既有分析器警告。未手动启动交互窗口。按相同命令再跑 vulkan4（tmp/mesh-materials-vulkan-k2hkb9rv，45646ms）及 d3d3（tmp/mesh-materials-d3d12-z1rnze7h，48054ms），两端各 28 阶段、30 PNG 通过，扫描无 VUID、同步危险或 D3D12 错误。CEF 有操作系统性能计数器告警。首帧按实际绘制输入检查，像素为稳定帧。全表面失效的清屏分支仅做代码复核。

m5post 复核公开接口与启动步骤、boot 产物、双端 28 阶段及历史 19,1 通过，确认可归档。

## 整批收尾复审

12 项提交后，materials_batch_acceptance 核对 4603181..84cc7b7 与原任务、日志、报告及画面，发现网页仍称组件未交付及缺少四项查询示例，已更新。materials_batch_regression 复查相同范围，指出显式写入中可释放重挂、放弃改用外部版本时原句柄滞后、试玩时创建漏检。核实均成立。以下补充验收统一使用 out/mat/9，保留原验收与原日志。

补测前审由 a4plan 独立核对场景，a4criteria 和 finalcriteria 核对判据，a4plan 和 finalcriteria 复核修订后方案通过。避免外部版本与草稿碰巧相同，使用四值及两份不同的合法资产。原句柄必须在重开前读到采用结果。保护接管登记时保留普通释放重挂检查，在注册 C# 探针前单独测试对照重导入，避免覆盖原两轮计数。同时验证候选双方均不能切换写入状态、回滚不动原登记。试玩前读取菜单代次，试玩中拒绝时检查具体原因、状态和三处无写入，停止后用同一请求内容和新请求号验证正常路径。

完整构建及登记、外部版本和重导入补测结果见同期 ASSET-02 记录。网页静态检查 149 个标识、144 个 href 和 11 个 src，无重复标识、悬空引用或源码、Markdown 链接。两次 GameInputTests --script-compiler 分别留在 logs/integrated-compiler.log 和修订后的 logs/review-input.log，退出码均为 0。

按 MAT-05 原命令再执行 vkfinal（tmp/mesh-materials-vulkan-od8v2hjr，50497ms）及 dxfinal（tmp/mesh-materials-d3d12-09hjwrrz，48036ms）。两端均保留 28 阶段、30 张画面，重挂 8→15。日志 Rejected Models/PlayGuard.mat 证明试玩拒绝并于停止后以原入参成功，检查两端默认内容、登记、选中状态、场景脏和 Gold 三步历史及未保存字节。未命中 VUID、SYNC-HAZARD、D3D12 ERROR、Validation Error。

两位整批复审者已只读复核相关修订及双端日志。实现复审认可三条原问题已解决，未见新增封装越界。验收复审确认原断言保留，双端各 30 张画面和 222 份磁盘快照与上一轮一致，核对 history-final 及浏览器、面板与常规回归。原始重载单项 reload-final 由主执行者随后核对，详见 ASSET-04 记录。12 个归档共 106 个已勾任务，原 105 个任务保留。复审未将手动启动、色板弹层连续拖动、全部表面失效清屏及提交阶段二次冲突算作独立实测。
