# 执行记录

基线 0a0bf32，目标 12-21 06:30（北京时间）。本地证据目录 out/mat/8/。

m4plan 与 m4criteria 前审确认原默认 AgentControl 不是 ECS 工程、编辑代次不是修订、单物体相机自动居中、无删除 UI、编辑器空闲与离屏不等同。已修订工件，固定独立变体、同代次删除、双锚点、真实查询与像素、会话失效、候选试建和未选包证据。

修订后双方复核通过。受控样例固定 Other.scene 的 X=-0.25、Tint 青色，目标红→品红→移除→白色默认→品红，线性 RGBA8 预览按 Fit 边界 ±0.875、余量 1.25，Game 按单位投影，在目标、原位置和锚点的 3×3 区域逐通道容差 2。add-mesh 在两轮试玩后。新建 4.0 场景记录仅用既有 v4 格式。MeshEcs 关闭与开启分别 dotnet build --artifacts-path 通过，含 WindowsBase 版本警告。build 首次新增测试传入 std::string 给 const char* 编译失败，已改 c_str() 后重建。

build2 通过，BUILD SUCCESSFUL 93.0s；optional 通过，Empty 无 ECS 依赖，1/1/2。views1 运行设计命令，tmp/mesh-views-vulkan-u9syio6v，editor.json 35953ms 通过。对照 project/test_output/views.tsv、18 张 PNG、trace.txt，核对每阶段集合、网格、姿态与分支，实际 Game 空闲和两轮试玩，独立会话首次值均为 0.375 与品红，游戏原点，退役各 4 项。候选在 PreparePreview 主动拒绝，回退仍可编辑到 0.25，再由 B 试建后直接发布。额外已检查整目录日志未见图形验证错误。样例观测按既有 shader 验收方式只在隔离工程增加读数和玩法夹具，不写入宿主接口。网页手册新增步骤、代码及绘制和试玩位置对照表。

ecs 运行 Tools/check_game_modules.py --ecs --backend vulkan --build-dir out/build/x64-relWithDebugInfo，A/A/A/A/B 五轮独立 World、初值、移动、旧句柄、文件以及工厂恢复和热重载通过。

另跑 Test/GameInputTests（input）及 GPUBackendTester --test TestCSharpScene --backend vulkan --headless 10 --report report.json（scene 314ms）通过。原 --ecs 证据位于 tmp/game-modules-editor-vulkan-y8n5pwbk。

复审发现稠密池尾行补位会改变同着色器等深绘制顺序。m4plan 与 m4criteria 均确认反例和判据。MeshView 按当前几何索引输出，独立三实体实测原序 A B C，同代次删 A 后按顺序检查 B 绿 C 蓝，保留原失效断言。只验证绘制输入顺序，不把通用读查询约束为有序。网页改用随附 Triangle.scene 的原色。

仅选入工程及其夹具修改后，sample2 直接构建启用 MeshEcs 的工程通过。views2 同命令在 tmp/mesh-views-vulkan-s_k_avfx 重新构建并运行，42248ms 通过，原 16 阶段及所有 PNG 保留，trace.txt 四次 ordered B C。未知和不符版本仅在这里验证不投影、磁盘原件不变，保存与重读见 3D-03。

m4post 只读复核修订、补测和 16 阶段 18 张图通过，准予归档。
