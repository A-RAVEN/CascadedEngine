# Tasks: imgui-docking-sceneview

> 验收口径：每条给「命令 / 产物 + 期望读数」，期望写死；红态存 evidence/。构建唯一 python build.py --config Debug。临时文件 %TEMP% 用完即清，证据只进本 change evidence/。实现类子 agent，构建/测试/视觉主循环。**spike 1.1 用现有绑定（CreateGPUTexture/ScriptRenderTarget），不依赖新接口；门禁只挡 5.1（排序消费），2.1/3.1/4.1 可并行。** 文档同步按 CLAUDE.md 生命周期表。

## 1. spike：跨图排序（门禁，只挡 5.1）
- [x] 1.1 最小 spike（现有绑定）：C# `CreateGPUTexture` 建外部 GPUTexture → OnFrame 内 `ScriptRenderTarget` 渲**动态场景**（帧号驱动颜色）立即 ExecuteGraph → 经**临时 SceneView 入参**或现有显示钩子交 C++ 采样 → 捕获。验证：绿态中心像素=写死当帧 RGBA；**红态① C# 未渲→场景 RT 中心零+RT 空哈希+捕获无当帧场景色；红态② C# 后渲（延迟到 Draw 后）→旧帧颜色≠当帧**。结构化读数｛中心 RGBA、RT 哈希、帧号｝。不通过→报主循环重设计 D4，仅停 5.1（evidence/1.1-*.txt）。

## 2. 反向回调 + 门控帧路径
- [x] 2.1 `IImGuiUI`（CA_BIND_REVERSE，OnFrame，主线程 MUST）头 + 反向绑定落地；IMGUIContext 门控新帧路径 NewFrame→dockspace→OnFrame→Render→Draw（单一回调）；C++ 独立相位标记+共享帧号；门控默认关保持 UpdateIMGUI/demo。验收：相位序列正确（**红态挪位红**）；门控关 TestIMGUI 零差异；未注册空态不崩（evidence/2.1-*.txt）。

## 3. C++ docking 布局
- [x] 3.1 DockBuilder 摆默认节点按名分配；不暴露 C#；跑前清 imgui.ini。验收：窗矩形落节点内（结构化读数）；**红态：去 dockspace 则窗矩形浮动**；IImGui/IImGuiUI 表面无 docking 方法（evidence/3.1-*.txt）。

## 4. SceneView 显示侧 + 绑定 + MODIFIED 同步
- [x] 4.1 `IImGui.SceneView(title,id,shared_ptr<GPUTexture> const&)→imgui_display::SceneViewRect`（IImGui.h 加四 float 记录；shared_ptr 入参+纯标量返回，CodeGen 实测退出 0，生成器零改）；零尺寸显式跳过+日志（不静默绑字体纹理）；审计 INTERFACES 补 IImGuiUI + 主表 IImGui 6 行 + IImGuiUI 反向行 + 谁实现表 + 汇总 121；**同步生效规范 editor-imgui-framework + IImGui.h 注释**；基线换锚四步。验收：C# 传外部 GPUTexture 见真实像素、返回 SceneViewRect=活窗矩形（独立 oracle）；无值类返回/生成器零改；审计 121 对账过（evidence/4.1-*.txt）。

## 5. C# 渲染 + 可测 demo（依赖 1.1）
- [x] 5.1 C# OnFrame 渲自有 GPUTexture + SceneView 提交；**Imgui.slang SampleFont `.aaaa`→`.rgba`**（场景 RGB 显示；字体不回归＝TestIMGUI/字体用例零差异）；headless 用例结构化读数三红态互异（未渲零/后渲旧色/无 dock 浮动）。验收：绿态见 docked SceneView 真实当帧像素；三红态读数互异且异于绿态；字体渲染零回归（evidence/5.1-*.txt）。

- [x] 5.2 双 SceneView 验证（用户要求试）：C# 同帧建两个 SceneView 窗（SceneView/SceneView2，两张外部 GPUTexture、两种当帧色/两相机）；C++ DockBuilder 按名分配（同节点页签或拆分）。验收：两窗均 docked、各自捕获中心=各自当帧色（互异）；**红态：共用一张 RT 则同色判红**；交互截图见两 SceneView 页签（evidence/5.2-*.txt + 截图）。

## 6. 验收（主循环）
- [x] 6.1 回归 run-all 两后端零差异 + CoreTests + 基线换锚对照（evidence/6.1-*.txt）。
- [x] 6.2 截图视觉（PrintWindow 不置前）：docked SceneView 见真实场景渲染（evidence/6.2-截图.png + 核对）。
- [x] 6.3 编译验证（最后）：BUILD SUCCESSFUL（evidence/6.3-构建.txt）。

## 修订记录（对抗审查首轮，五面归并，主循环复核）
1. **RT 所有权翻转 C#**（影响-001/存在-001/002/一致-001/003）：内部 ImageHandle 图局部/跨帧不稳/值类不能返回/Render 后才分配 → 改 C# CreateGPUTexture 外部 GPUTexture、OnFrame 立即渲、作入参传 SceneView；跨图共享+时序自然成立。
2. **SceneView 签名**（溯源-003/存在-001/一致-001）：`{ImageHandle,rect}` 返回无投影 → 改 `SceneView(title,id,GPUTexture const&)→FloatRect`（入参接口+纯标量返回，现有支持，生成器零改）；rect 点名 cawindow::FloatRect（溯源-002）。
3. **单一 OnFrame + 门控**（一致-002/影响-002）：删 D5 第二入口；spec 相位 scoped 门控新路径；门控默认关 TestIMGUI 不回归；生产 UpdateIMGUI 后置。
4. **spike 门禁依赖**（一致-003）：1.1 用现有绑定、不依赖新接口；门禁只挡 5.1。
5. **可失败性**（验收-001/002/003/004）：动态场景+写死当帧 RGBA+结构化读数｛窗矩形/中心像素/RT 哈希/pass 数/帧号｝；三红态互异；相位独立标记+共享帧号；清 imgui.ini；「grep 无 DockSpace」改正面布局断言。
6. **零尺寸显式态**（溯源-004）：rect≤0 显式跳过+日志，不静默绑字体纹理。
7. **MODIFIED + 审计计数**（一致-004/影响-003/存在-003）：MODIFIED editor-imgui-framework（五→六方法、注释 superseded）；INTERFACES 补 IImGuiUI；汇总 121；谁实现表落任务。
8. **线程 MUST**（影响-004）：OnFrame 主线程边界进 spec。
9. **SceneView 签名再修正**（实现子 agent CodeGen 实测，停工③裁定）：改前 `SceneView(string,int,GPUTexture const&)→cawindow::FloatRect`（裸接口 const& 入参/typedef FloatRect 返回被生成器拒绝，退出 1）；改后 `SceneView(castl::string const&,int32,castl::shared_ptr<GPUTexture> const&)→imgui_display::SceneViewRect`（IImGui.h 加四 float 纯标量记录；shared_ptr 入参+本命名空间记录返回，实测退出 0）。选 3a（命名记录）弃 3b（四 float 出参元组）。独立 oracle 判据不变。proposal/design/两 spec/4.1 同步。
10. **Imgui.slang 采样修正**（实现子 agent 停工③授权）：SampleFont `.aaaa`→`.rgba`。改前只采 alpha→SceneView 外部纹理（alpha=1）显示纯白；改后采 RGBA→场景 RGB 可见。字体不回归依据：字体图集 RGB 恒 255（imgui_draw.cpp GetTexDataAsRGBA32 IM_COL32(255,255,255,alpha)），改后文字＝顶点色×(1,1,1,coverage)。加进 Impact/5.1，字体零回归作验收。
11. **未渲红态口径 + 布局过渡根因**（S5 实测后修正）：改前「未渲＝捕获中心零」不可达（全零纹理 alpha=0 透明、ImGui 窗背景透出 14,14,14）；改后「场景 RT 中心零 + RT 空哈希 + 捕获≠当帧色」三层。布局过渡改前 C# 图内多调 Finalize 与跨图缓存状态打架→验证层报 RT→采样缺过渡；改后删该 Finalize，靠后端跨图缓存状态（VulkanGraphExecutor/GPUGraphExecutor ApplyExternalResourceStates）在 ImGui 采样图首用自动发 barrier，两后端同机制。spec/1.1/5.1 同步。