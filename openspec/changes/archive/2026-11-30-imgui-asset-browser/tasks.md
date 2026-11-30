# Tasks: imgui-asset-browser

> 验收口径：每条给「命令 / 产物 + 期望读数」，期望写死；红态存 evidence/。构建唯一 python build.py --config Debug。临时文件 %TEMP% 用完即清（UDF=`%TEMP%\cascaded-imgui-asset-browser` 用后清理检查），证据只进本 change evidence/。实现类子 agent，构建/测试/视觉主循环。文档同步按 CLAUDE.md 生命周期表（含 openspec/specs/editor-window-panel MODIFIED 同步）。

## 1. 仅后端模式 + 通用宿主提炼
- [x] 1.1 EditorService 加 `CASCADED_EDITOR_SHELL=off`（跳过 CreateEditorWindow 壳，监听/协议/源显示照常）+ **off 正就绪读数**（state=running 不依赖窗非空、含 shell=off 标记）；门控进 DockingEnvGuard 与各用例环境清理清单。同步 openspec/specs/editor-window-panel（MODIFIED 已备）。验收：off 起服务 `list-assets` 返回真实条目、无壳窗无控制器（枚举可核）、就绪读数 state=running+shell=off（**红态：off 仍建壳判红；停 starting 判红**）；不设门控 TestEditorWindowPanel 零差异（evidence/1.1-*.txt）。
- [x] 1.2 提炼 `WebViewPanelHost`（传输：离屏子窗/DPI/srgb/CapturePreview 桥/CDP/**导航 4xx/5xx 一律失败**；配置：URL/尺寸/UDF/门控前缀/握手脚本/oracle 解析/读数 writer）；`WebViewPanelProbe` 改用之（保留 #btn 脚本与读数键）；`Host.cs` Tick/Shutdown 挂 spike+资产两探针。验收：TestImGuiWebViewPanel 绿/红全序列**稳定键集**零回归（通过/失败集合+capture/click/nav 键一致，帧号/耗时/UDF 收尾不比对）；导航 503 显式失败（**红态：503 当成功判红**）（evidence/1.2-*.txt）。

## 2. 资产浏览器 ImGui 窗
- [x] 2.1 `AssetBrowserProbe`（资产树 oracle 脚本：条目数/顶层目录名/details.open/可见行数）+ `SceneView("资产浏览器", id, tex)` 单调用 + **IMGUIContext.cpp DockBuilder 名单加「资产浏览器」→底部独立节点**（不与 Console 同页签）+ 尺寸 480x320。验收：真实根只读显示 oracle 顶层目录含 Shaders/Game/Images、条目数==30（SOURCE_DISPLAY=on 口径）；计数键 webview_capture_ok/fail/skip 在（**缺键判红**）；**红③显式白底页→像素=(255,255,255) 且读不到目录名（双条件）**（evidence/2.1-*.txt）。

## 3. 可点资产树（完整转发链）+ 红态
- [x] 3.1 点击走「oracle 矩形→ImGui 内容区坐标→io 鼠标注入→探针 CDP 转发」完整链（**不直发 CDP**）。验收：点 Shaders→`details.open` true→false 且可见行数减（**红②不转发→open 不变**）；临时 fixture 根（镜像结构）写 `Shaders/__probe__.slang`→点刷新→条目出现、删→刷新→消失，remove_all 清理且**仓库 CAResources git status 零写入**；**红①无服务→导航失败显式报错（命名错误码）**（evidence/3.1-*.txt）。

## 4. 验收（主循环）
- [x] 4.1 回归：run-all 两后端零差异 + CoreTests + TestEditorWindowPanel/TestEditorAssetBrowser/TestCodeSourceDisplay/TestUnifiedContentModel/TestImGuiWebViewPanel/TestImGuiDockingSceneView 不回归（evidence/4.1-*.txt）。
- [x] 4.2 截图视觉（PrintWindow 不置前）：交互 HOLD 模式 ImGui 窗内真实资产树（写死：Shaders/Game/Images + GameEntry.cs）（evidence/4.2-shot.png + 核对记录）。
- [x] 4.3 编译验证（最后）：BUILD SUCCESSFUL + 复跑一致（evidence/4.3-构建.txt）。

## 修订记录（对抗审查首轮，五面 19 claim，主循环复核归并）
1. **页面交互事实纠正**（验收-001/002、溯源-001/002/003，blocking）：assets.ts 无文件选中（全文无 selected、唯一监听=刷新按钮）、目录默认全展开（:102 open=true 无条件，点击=折叠）、无重载计数/时间戳。改前判据「点击展开且条目数增/点击文件选中/刷新重载计数」全废；改后：可点面=折叠（details.open true→false+可见行数减）/刷新/滚动，**删文件选中**（要加需前端另立批），刷新信号走临时根写文件→点刷新→条目出现（端到端）。
2. **SceneView 调用形态**（一致-001，blocking）：改前 `Begin+SceneView(id,tex)+End`（两参+外包）；改后 `SceneView("资产浏览器", id, tex)` 三参单调用（内部自带 Begin/End，与 spike 探针一致）。
3. **SHELL 门控与生效规范冲突**（一致-002，blocking）：Modified Capabilities 空不自洽——editor-window-panel「必须建窗」是无条件 MUST。补 MODIFIED delta（壳创建挂 SHELL=on 默认，off 仅后端+正就绪读数），off 停 starting 与「没建好」同形问题一并修（影响-003）。
4. **前端零改动绝对化**（一致-003，blocking）：删「CSS 微调留对照」允诺（CSS 在 assets.html 内，属前端）；页面已自适应（flex-wrap+overflow:auto），480x320 块形直接渲染；「spike 时核实响应式」空话删（spike 从未加载 assets.html）。
5. **dock 节点定案**（一致-004+存在-001，blocking）：DockBuilder 名单 C++ 写死五窗，新窗必须登记 IMGUIContext.cpp（Impact 补列）；选**底部独立节点**（不与 Console 同页签——页签只有选中页渲染，截图会拍 Console）；尺寸写死 480x320（spike 常量）。
6. **点击必须走完整转发链**（验收-004，blocking）：改前允许按页面坐标直发 CDP（绕过转发，绿态不证明用户可点）；改后 oracle 矩形→ImGui 内容区坐标→io 鼠标注入→探针 CDP 转发，红②=不转发则 open 不变。
7. **刷新判据真实性**（影响-001）：assets-changed 非磁盘监听（只在 list-assets 处理时广播）、页面不轮询——「改文件→N 帧列表变」是自证。改后：临时根写文件→**点刷新**→重列+广播→条目出现（端到端含 WS）。
8. **真实根写入防护**（影响-004）：显示判据用真实根**只读**；写/刷新判据用**临时 fixture 根**（镜像结构，remove_all 清理，仓库 CAResources git status 零写入判据）——照既有 TestEditorAssetBrowser 模式。
9. **通用宿主范围**（存在-002、影响-002，blocking）：spike 宿主握手脚本写死 #btn、显示/计数在探针不在宿主、导航只判 IsSuccess（503 会当成功）。改后：传输/配置分离（握手脚本/oracle/读数 writer 入配置）、导航 4xx/5xx 一律失败（对齐壳口径）、Host.cs Tick/Shutdown 挂两探针（漏挂残留控制器/UDF，spike 曾实测 partial:5）。
10. **spike 零回归口径**（验收附加、影响-002）：归档基线含帧号/耗时/UDF 收尾等运行相关值，「逐项相同」不可复核；改**稳定键集**（通过/失败集合+capture/click/nav 键）。
11. **门控清理与 off 读数**（影响-003）：CASCADED_EDITOR_SHELL 进 DockingEnvGuard/各用例清理清单（残留 =off 让四用例 40s 超时不点名门控）；off 补 state=running+shell=off 正读数。
12. **端口与细节**（溯源-004）：184xx 非既有（0 命中），改述「新选 184xx（<49152 动态起点）」；30 条目注明=29 文件+1 source-omitted（SOURCE_DISPLAY=on 口径，off 则 29）；行号锚点修正（list-assets 分派 :878、广播 :1623）；bin/editor-web 指 out/build/<preset>/bin/editor-web。