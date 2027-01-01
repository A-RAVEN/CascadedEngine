## MODIFIED Requirements

### Requirement: 零编辑复杂度的只读实时拓扑监视器与 CLI 自省

引擎 MUST 在保持 `PKG-03` 依赖隔离的前提下（`Scripting.Managed` 仅定义纯数据快照契约，`Scripting.Editor` 不静态引用 `Cascaded.Animation.dll`）提供只读动画拓扑自省与实时监视：
- `CLI-01` `CommandBus` MUST 通过 `EngineCommands.Register` 注册只读命令 `anim.inspect`，支持输出完整拓扑+实时态 JSON 及通过 `EngineCommandResult.SuccessObject(mermaidText)` 返回的合法 Mermaid `stateDiagram-v2` 文本（多实体复合态按实体唯一前缀防全局状态 ID 碰撞）；动画实例自身轻量记录最近转换信息，查询时按需构建快照，关闭监视器时零持续快照分配；注销时校验提供者引用防止旧实例延迟销毁误删同名新实例；
- 编辑器 MUST 提供只读「动画监视器」（ImGui 面板 + 登记入 Vite 构建、`build.py` 产物检查与 `EditorProtocol`/`EditorService` 白名单的只读自动分层拓扑图 `anim-graph.html`）呈现活跃状态、进度、转换轨迹、Montage/层权重、Inertializer 衰减与实时活跃边高亮（严格只读、零节点编辑落盘）；
- 编辑器展示 `anim-graph.html` MUST 通过内置 `ICefPanel` 停靠面板模式切换（`CefPanelHost`）完成内嵌渲染，MUST NOT 通过 `Process.Start(UseShellExecute = true)` 启动系统外部浏览器；`EditorService` 在 `anim-graph.html` 缺失时 MUST 返回显式 `503` 中文诊断页。

#### Scenario: CLI 导出 Mermaid 与编辑器内嵌只读拓扑视图实时反映运行态
- **WHEN** 监视器未开启状态下，角色先执行状态转换并播放 Montage，随后首次调用 `anim.inspect`（`format=json` 与 `format=mermaid`）并在编辑器内通过内置面板打开 `anim-graph.html`
- **THEN** JSON 快照 MUST 按需即时构建并准确包含全部声明状态、自动捕获的条件表达式、当前活跃状态/进度、最近转换边与 Montage 权重；Mermaid 返回值 MUST 为合法 JSON 字符串且解码内容为合法 `stateDiagram-v2` 包含全部声明边且多实体无全局 ID 冲突；编辑器 MUST 在内置 CEF 面板中直接呈现只读拓扑图且不弹出外部浏览器；未查询且未开监视器时零快照构建开销
