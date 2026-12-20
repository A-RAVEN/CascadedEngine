# 执行记录

基线 4befc13，目标 12-21 05:30（北京时间）。本地证据目录 out/mat/7/。

a4plan、a4criteria 初审。确认选择重开丢干净历史、未编辑无登记资产遗漏、历史稳定往返、候选 OnStart 后仍可变动、原上下文计数和可用真实入口。按意见在设计末节、规格及任务修订并保留原场景，独立运行历史扩展。

两位审查者一致复核通过。固定原版与扩展版均先验 15,1,73,False,0。扩展版在原 check 之后另外三个拒绝候选，各载入一次，失败点分开定位 undo、redo、无登记的已知文档。此时用单独只读弱引用探针精确验证 18,1，不再触发会 SaveAll 的原 check。兼容范围及菜单修改复用原成功代次。

资产层添加只含快照的文档历史及连续预览。候选阶段按注册表检查所有弱登记文档并在提交前复核已编辑内容。Inspector 新增独立历史行；原两套窗口事件测试随布局下移一行，断言保留。菜单换代复用原 assets-changed 通知。audit 191 项，methods 580 槽，native 完整构建通过。input 和 codecs 通过。ninja1 构建扩展夹具，history1 运行中。

host 和 imgui 通过。history1 原重载检查 15,1,73,False,0 通过，拖动实读 16、42、59，释放后才新增一步；保存后跨文档切换和分叉、回到相同内容、试玩隔离、候选 OnStart 44→18 后回滚、兼容换代 100→120 及新菜单均按预期。仅旧历史不兼容分别命中 B.tune 的 undo[0] 和 redo[0]。第三个用例的临时源码多余引号造成 CS1003，未到达所需验证点。修复为按属性名末尾插入版本，将复跑。补了引用清空的撤销重做和回滚步数断言。

build2 完整 build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 通过。history2 在独立目录设置 CASCADED_HISTORY_ACCEPTANCE=1 与 CASCADED_RELOAD_ACCEPTANCE=1，运行 GPUBackendTester --test TestEditorAgentControl --headless 10 --backend vulkan --report report.json，204537ms 通过。原 15,1,73,False,0 保持，候选 17、18、19 分别命中 B.tune 的 undo[0]、redo[0] 及 Unlisted.cold 未登记的文档，旧菜单、预览、保存点及恢复后新版本验证通过，额外 GC 18,1。截图 inspect-history-*.png 和原日志位于 history2/test_output。滑块使用真实按压移动释放，色板点击截图未单独证明弹出层的连续拖动，引用清空后 undo/redo 实测。常规 TestEditorAgentControl 同命令无扩展开关，normal 21578ms 通过。

原重载路径 reload 同命令只开启 CASCADED_RELOAD_ACCEPTANCE=1，160961ms 通过，原 15,1,73,False,0、101 与生命周期断言保留。

a4post 暂缓归档。确认命令未隔离选择代次及重载可能用文档覆盖运行期分歧值。给 Inspector 按钮统一追加选择代次标识，准备与提交前检查真实槽内容。仅当原文档无登记且现已准备的值与文档完全一致时，允许初次编辑取得它的写权。a4plan 和 a4criteria 复核补测通过。窗口按住 B 保存时核对实际激活及鼠标按下，切到 A 松开，检查两端文件与原值；18/1 后通过原读者改成 53，拒绝并复原 44，检查 19/1，再选 A 确认 3/1 且脏，最后恢复合法源码重试。

build3 全量入口成功，host3 TestGeneratedAssetCodecs 355ms 及 input3 通过。history3 同扩展命令 212337ms 通过，真实按住 B 跨目标释放未写盘。候选 17～19 命中各独立历史失败点，20 命中 A.tune 编辑预览外部修改。两次原句柄读回 53，复原 44，19,1 及后续重试全部通过。

a4post 独立复核修复、截图、测试原始日志和隔离工程文件，通过。提交阶段二次冲突仅检查代码，实际外部冲突命中准备阶段。修复后 normal3 常规 21924ms、reload3 单独重载 163697ms 通过，核对原 15,1,73,False,0 和 101,detached / 73,restored / shared,isolated,replaced,retired。

## 整批复审补测

确认并修复试玩期间创建入口漏检，宿主在场景文档锁内检查 Play.Busy 并执行创建。保留 catalog 和 select 读取，协议和网页已同步。双端试玩拒绝与停止后成功的前审及结果见 MAT-05 整批记录。另见 ASSET-02 对放弃草稿、批量写回和登记的复审补正。

使用同一最终构建在 out/mat/9 新目录运行 GPUBackendTester --backend vulkan --headless 10 --report report.json，TestEditorAgentControl 加 CASCADED_HISTORY_ACCEPTANCE=1、CASCADED_RELOAD_ACCEPTANCE=1（history-final）214775ms 通过。原始记录保留 15,1,73,False,0 及 101,detached / 73,restored / shared,isolated,replaced,retired。候选 17、18、19 命中 undo[0]、redo[0]、未登记的文档，18,1。候选 20 拒绝外部修改，前后原句柄 53，复原 44，19,1，选回 A 为 3/1 且脏。TestEditorAssetBrowser（browser-final）2257ms，TestCefWebPanel（cef-final）10026ms 和常规 TestEditorAgentControl（normal-final）22134ms 均通过。

另用相同入口只设 CASCADED_RELOAD_ACCEPTANCE=1，reload-final 163121ms 通过，15,1,73,False,0 和 101,detached / 73,restored / shared,isolated,replaced,retired 均保留。
