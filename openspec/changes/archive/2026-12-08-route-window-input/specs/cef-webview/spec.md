## MODIFIED Requirements

### Requirement: 资产浏览器面板必须用 CEF 实时帧、CEF 原生输入与 CDP oracle

`ImGuiEditorShell` 资产浏览器面板纹理源 MUST 为 `CefPanelHost`（CEF 实时帧），MUST NOT 再经 CapturePreview 快照；鼠标输入 MUST 经 CEF 原生 `SendMouse*`（主视口相对坐标系，含浮窗态换算）；oracle MUST 经 CDP 读取（CEF 开 `--remote-debugging-port`；**实现 = 新写 C# 迷你 CDP 客户端**：`HttpClient` 取 `/json/list` + `ClientWebSocket` 发 `Runtime.evaluate`——现有 oracle 是 WebView2 `ExecuteScriptAsync`，全仓无 CDP 客户端，不存在「零改复用」）；`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` MUST 随快照链退役删除（代码 + 配置表 + `CSharpHost/README.md` 第 191 行整段）；`WebViewPanelHost` 类与快照能力 MUST 保留（消费者为 `TestImGuiAssetBrowser`/`TestImGuiWebViewPanel`）。**CEF 视图尺寸 MUST 跟随面板内容区尺寸**（内容区变化时 WasResized，物理像素），显示 MUST NOT 拉伸变形（纹理宽高比 = 内容区宽高比；用户 2026-12-02 明令：「CEF视图固定尺寸这个规格从一开始就不该存在」）；输入映射与 oracle 页内坐标 MUST 按当前视图尺寸换算，MUST NOT 写死 1280×720。面板 MUST 按真实键盘焦点接收编辑键、提交文本与 Windows IME 组合更新、提交和取消；浮窗候选位置 MUST 跟随实际输入框。失焦或页签隐藏 MUST 结束活跃组合并释放文本焦点。

#### Scenario: 面板实时且可交互

- **WHEN** D1a 动态测试页（CEF 视图跟随面板内容区，采样按实际视图尺寸换算）嵌入面板连续显示，且真实鼠标（SendInput 链）在 assets.html 面板滚轮 + 点击树节点
- **THEN** 帧计数器条纹连续 120 帧前进；树滚动可见、`details.open` 1→0（CDP oracle 读回）；**输入帧号差**（注入时记录 CEF 回调序号，反映=后续帧 CDP oracle 读到 `details.open` 变化或条纹/rAF 计数变化）≤2 个回调帧（首版容差，apply 实测分布后按 §7 可调）；**红态：退回快照纹理（门控 `snapshot-fallback`）或 CDP 合成输入判红**

#### Scenario: 浮窗态输入坐标正确

- **WHEN** 资产浏览器拖出为平台视口后滚轮/点击
- **THEN** 命中判定与页面坐标 MUST 用事件窗口局部坐标换算到主视口相对（editor-imgui-shell 修订记录 15 的同一坐标系），转发计数增长

#### Scenario: 在资产搜索框输入中文
- **WHEN** 用户点击资产搜索框，通过系统拼音输入法组合并选词，随后用退格修改查询
- **THEN** 预编辑期间可见组合反馈，系统候选随当前输入框定位；选词只提交一次，最终搜索框文本及过滤结果与输入相符，编辑器相机和玩法动作没有副作用

#### Scenario: 组合取消与切换目标
- **WHEN** 在资产搜索框组合期间按 Escape 取消，再次组合时切换到 Console 页签，随后聚焦 Inspector 并输入
- **THEN** 取消和隐藏均不会留下半段提交、重复字符或活动候选；隐藏面板不再接收文本，新焦点可正常编辑；同样的焦点与候选定位规则适用于浮动资产窗
