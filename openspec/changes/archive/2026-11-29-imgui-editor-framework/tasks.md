# Tasks: imgui-editor-framework（首批最小绑定切片）

> 验收口径：每条给「命令 / 产物 + 期望读数」，期望写死；红态存 evidence/。构建唯一 python build.py --config Debug。临时文件 %TEMP% 用完即清，证据只进本 change evidence/。实现类子 agent，构建/测试/视觉主循环。文档同步按 CLAUDE.md「功能生命周期文档同步」表。**首批=绑定链路可测；C# 框架/Image/InputText/反向回调/编辑器接入后置另立 change。**

## 1. 绑定 + 注册落地
- [x] 1.1 `imgui_display::IImGui`（CA_BIND，5 方法 Begin/End/Button/Text/Checkbox，design D2 形状）头放 IMGUIContext；build.py CODEGEN_BINDINGS/CODEGEN_REGISTRIES 登记；`python build.py --config Debug --update-ids` 发号；check_bindable_audit INTERFACES + 主审计表补 5 行（114→119）+ **「谁实现」表补 IImGui 正向行**。验收：构建产出 imgui_display__IImGui.Bindings.cpp/.cs；审计对账过（主表 119 + 谁实现表）；编号连续（evidence/1.1-*.txt）。
- [x] 1.2 `ImGuiBinding : IImGui` 实现转发 ImGui::；IMGUIContext CMake 链 **ScriptHost** + 补 include 目录；CSharpHost **kBindingPolicies 补 IImGui 行** + SetInterfaceInstance 登记。验收：C# 经 **get_interface_api** 取非空 IImGui；**红态：缺 kBindingPolicies 行则 get_interface_api 返 0、C# 取空**（evidence/1.2-*.txt）。

## 2. 可测 demo
- [x] 2.1 新测试 `TestImGuiBinding`（独立进程）：C# 探针（host.Tick 驱动）经绑定调 IImGui.Begin("绑定测试窗")/Button("点击我")/Checkbox/End 写返回值到读数文件；C++ 包帧（NewFrame→host.Tick→Render→renderBackend Draw）；**输入注入** io.AddMouseButtonEvent 于 Button 矩形中心、按下+释放两帧；**独立 oracle** ImGui::GetItemRectMin/Max 取矩形定坐标。验收：Button 有点击 true/无点击 false（**红态：去 ImGuiBinding.Button 转发则有点击仍 false**）；Checkbox 注入翻转返回值变（**红态：去转发不变**）（evidence/2.1-*.txt）。
- [x] 2.2 截图视觉（主循环）：抓 demo 窗口 read_image 核对**写死值**——窗口标题「绑定测试窗」、Button 标签「点击我」、Button 矩形坐标±2px。验收：evidence/2.2-截图.png + 核对记录；现有 C++ demo 截图不满足（标题/标签不同）。

## 3. 验收（主循环）
- [x] 3.1 渲染走 renderBackend（renderGraph 路径读数）；**compile_commands.json 文件路径口径**无 imgui_impl_vulkan.cpp/dx12.cpp（**红态：加入 ExternalLib GLOB 顶层则清单出现该路径判红**，非符号串 grep）；回归 run-all 两后端 22 零差异 + CoreTests 26；**换锚四步**（csharp-bindings spec:421-430：全绿构建→封存旧锚 221→新锚重取→逐文件差异入档，evidence 含旧/新锚差异）（evidence/3.1-*.txt）。
- [x] 3.2 生成器改动**允许清单**（本批预期空）+ 锁/审计合规改动单独列明；未跟踪新文件用**文件内容哈希**核（非 git diff）（evidence/3.2-*.txt）。
- [x] 3.3 编译验证（最后，主循环）：build 成功 + 复跑一致。验收：BUILD SUCCESSFUL（evidence/3.3-构建.txt）。

## 修订记录
### 首轮（五面 20 claim）→ 重切 scope（用户裁定）
见前轮：纠正假声称（生成器/注册路径/产物名）、补绑定落地/Image/InputText/可测性、编辑器接入后置。
### 二轮（五面仍大量 blocking）→ 切最小绑定切片（用户裁定）
1. **scope 再缩**（验收/一致/溯源/影响 r2）：完整框架集成点太多、技术与可测性未落地，两轮收敛不了。本批只留 IImGui 5 方法（Begin/End/Button/Text/Checkbox）+ ImGuiBinding + 正确注册 + C++ tester 可测 demo；**C# 框架/Image/InputText/反向回调/编辑器全后置**（proposal 后置清单）。
2. **注册落地硬点**（影响-r2-001/存在-r2-001）：ScriptHost 目标名（非 ScriptHost_Interface）+ include 目录 + kBindingPolicies 补行 + C# 经 get_interface_api（非 GetInterfaceInstance）；落 D1/tasks 1.2 + 红态。
3. **Image/InputText 后置**（一致-r2-001/溯源-r2-002/003）：Image 桥被 Draw AllocImage 覆盖、InputText ImGui 无截断标志+字节vs字符——技术复杂，移出首批，后置各自 change。
4. **可测性落地**（验收-r2-001/003/004/溯源-r2-004）：输入注入带坐标+按下/释放两帧；读数文件 C# 写→C++ 读（既有方向）；独立 oracle ImGui::GetItemRectMin/Max（非框架自报）；截图写死标题/标签/坐标±2px；落 D4/tasks 2.1/2.2。
5. **判据口径**（验收-r2-002/004）：编译清单用 compile_commands.json 文件路径（非符号串 grep，红态加 GLOB）；生成器用允许清单；未跟踪新文件用文件哈希（非 git diff 恒空）；落 D5/tasks 3.1/3.2。
6. **审计谁实现表 + 换锚四步**（一致-r2-002/004）：审计补「谁实现」表 IImGui 正向行；基线锚 221 走 csharp-bindings spec:421-430 四步程序留对照；落 D3/tasks 1.1/3.1。
7. **EditorWindow 同名/12 控件**（一致-r2-003）：随 C# 框架后置（命名须避 Scripting.Managed.Editor.EditorWindow）；本批无框架。