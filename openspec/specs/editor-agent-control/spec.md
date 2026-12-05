# editor-agent-control Specification

## Purpose
规定编辑器如何向自动化客户端提供状态查询、语义操作和窗口遮挡时仍可验证的截图。客户端可以按帧核对编辑结果，并区分窗口被遮挡、最小化和控制接口关闭时的行为。
## Requirements
### Requirement: agent 截图必须 C++ 侧镜像捕获编码且遮挡自证

门控 `CASCADED_EDITOR_AGENT=1` 时，`ui-screenshot{target}` MUST 全程 C++ 侧完成（绑定面无 Readback，不扩绑定）：ImGui 绘制数据经既有 `Draw(GPUGraph*, ImageHandle captureTarget)` 镜像入口额外提交 captureRT（无请求帧 MUST NOT 执行，零常态开销）→ C++ Readback → WIC 编码 PNG → 落盘 `<工作区>\tmp\agent-shots\`，响应回 `{path, width, height}`；`target=window` 全帧、`target=panel:<窗口名>` 按窗矩形裁剪（±1px，取整同 waitForSizeNear 先例）。最小化时 MUST 回显式错误码 `E_AGENT_MINIMIZED`（MUST NOT 回空图/旧图）。门控关 MUST 回 `E_AGENT_DISABLED`。**内容自证判据**：被遮挡状态截图解码后 SceneView 区采样 MUST=(0,128,0) 绿底与 (255,0,0) 三角（editor-imgui-shell 写死色）、资产面板区页头 MUST 非纯色——不依赖前台参考图。

#### Scenario: 遮挡态内容自证

- **WHEN** 编辑器被其它窗口完全遮挡时 `ui-screenshot{target:"window"}`
- **THEN** PNG 解码采样：SceneView 区命中绿底/红三角写死色、资产面板区非纯色；**红态：`selftest=wrong-src`（捕获喂错纹理）→ 特征采样不符判红；门控关 → `E_AGENT_DISABLED`；最小化 → `E_AGENT_MINIMIZED`**

#### Scenario: panel 裁剪

- **WHEN** `ui-screenshot{target:"panel:资产浏览器"}`
- **THEN** PNG 尺寸 == 该窗矩形（±1px），内容为该面板区域

### Requirement: agent 驱动必须语义化且不经 OS 输入

`ui-action` MUST 支持：`select-tab{window}`（查 dock 节点页签矩形，在 UpdateDockingFrame 的 NewFrame 前注入点经 `AddMousePosEvent/AddMouseButtonEvent` 注入点击）与 `page-eval{expression}`（CefCdpClient 求值回 JSON）。ImGui 层 MUST NOT 合成 OS 输入（SendInput/mouse_event）；注入 MUST NOT 改 OS 键态（CefPanelHost.PumpInput 读 OS 真值，注入不触发页面转发）；agent 驱动期间用户操作鼠标的混合场景语义未定义（文档化边界）。门控关 MUST 回 `E_AGENT_DISABLED`。

#### Scenario: 零 OS 输入驱动闭环

- **WHEN** 仅用 ui-action/ui-query 完成「选中资产条目（page-eval）→切 Console 页签（select-tab）→切回」
- **THEN** 每步 ui-query 对账（选中路径/cef_tab_visible 0→1）；全程编辑器可被遮挡；**红态：`selftest=no-inject`（注入点跳过）→ 序列无效、断言判红**

### Requirement: agent 查询必须分组聚合且同 tick 可对账

`ui-query` MUST 回分组 JSON：`{tick, cpp:{窗矩形/节点 ID/页签选中}, shell:{cef_tab_visible 等}, page:{选中条目/计数文本/树行数}}`；各组字段名保留来源原命名（不强行同名）。`tick` MUST 为壳帧号；对账判据=响应各组值与该 tick 读数文件块同名键一致。门控关 MUST 回 `E_AGENT_DISABLED`。

#### Scenario: 同 tick 对账

- **WHEN** ui-query 返回后取响应 tick 对应读数块
- **THEN** cpp/shell 组同名键值 MUST 一致；**红态：`selftest=stale-query`（返回上一 tick 缓存）→ 对账判红**
