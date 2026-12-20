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
