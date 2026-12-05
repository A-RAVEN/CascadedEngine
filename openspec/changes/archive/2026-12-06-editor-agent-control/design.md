# design：编辑器 agent 控制面（对抗验证一轮修订版）

## D1 通道与门控

- 承载：既有 EditorService WS 协议（**默认端口 18390**，PROTOCOL.md「端口」节；18491 只是 TestEditorImGuiShell 的 env 覆盖值——初版写错，对抗验证更正），三条命令纯加法；PROTOCOL.md 先改、三侧镜像。
- 命令参数经 `CommandMessage.args` 扩展字段承载（既有 args 只有 title/width/height/path/kind——**扩 `target`/`expression` 两字段**，三侧镜像内；协议验收用**字段表逐字比对**不用 grep 名字计数）。
- 门控 `CASCADED_EDITOR_AGENT`（默认关）：关时三命令回 `E_AGENT_DISABLED`（点名门控名）；进环境清理守卫清单。

## D2 ui-screenshot（C++ 侧捕获+编码，绑定面零扩展）

- **C# 绑定面没有 Readback**（CRenderBackend.h 的 `CA_BIND_SKIP(Readback, …另立批)`；SpikeChannel.cs「读像素只在 C++」）——初版「Readback 回 C# 编码」不成立。改：**捕获、编码、落盘全部在 C++**：
  - IMGUIContext 按需镜像捕获：请求帧把 ImGui 绘制数据经既有 `Draw(GPUGraph*, ImageHandle captureTarget)` 镜像入口（IMGUIContext.h 现成）多喂一张 captureRT；
  - Readback（C++ 内部通道，present 证明同款同步模式）；
  - **WIC 编码 PNG**（Test/CefOsrSpike 的 png_wic 先例产品化，B8G8R8A8→通道序在编码时处理）；
  - 落盘 `<工作区>\tmp\agent-shots\<时间戳>.png`；C# 只把 `{path,width,height}` 回传 WS。
- `target` 取值：`window`（全帧）| `panel:<窗口名>`（按 C++ 窗矩形裁剪，±1px——取整规则同 CefPanelHost waitForSizeNear 先例）。
- **最小化行为**：最小化时帧循环照跑但 ImGui 视口 IsMinimized → 绘制跳过（IMGUIContext DrawSingleView 早退）→ 捕获 pass 无内容。命令 MUST 回显式错误码 `E_AGENT_MINIMIZED`，MUST NOT 回空图/旧图（新增错误码，三侧镜像）。
- 零常态开销：无请求帧不执行捕获 pass。

## D3 ui-action（收缩+仲裁边界）

- `select-tab{window}`：查含该窗的 dock 节点页签矩形 → **在 UpdateDockingFrame 的 NewFrame 前注入点**（编辑器壳实际帧路径）调 `ImGuiIO::AddMousePosEvent/AddMouseButtonEvent`（imgui.h 1.91.6 现成）。
- `page-eval{expression}`：CefCdpClient.Runtime.evaluate 既有链，回 JSON。
- ~~click-window~~ 删除（验收-004：对 CEF 面板是空操作——SceneView 只画 ImGui::Image；原生 ImGui 窗交互需求出现时再加）。
- **串扰边界**：注入是瞬时 io 事件、不改 OS 键态；CefPanelHost.PumpInput 读 OS 真值（GetCursorPos/GetAsyncKeyState），注入 select-tab 不会触发页面转发。混合场景（注入期间用户真按鼠标）语义未定义——文档化「agent 驱动期间用户不操作鼠标」，不做仲裁开关。
- MUST NOT 合成 OS 输入；真实 OS 链验收仍归 SendInput 用例（两轨并存）。

## D4 ui-query（分组 JSON + tick 对齐）

- 响应分组：`{tick, cpp:{窗矩形/节点 ID/页签选中}, shell:{cef_tab_visible 等}, page:{选中条目/计数文本/树行数}}`——三套来源格式各异（复合适配值/文本键/DOM），不强行同名；各组字段名保留来源原命名。
- **对账口径=同 tick**：响应带 `tick`（壳帧号），判据=与该 tick 的读数文件块同名键一致（读数每帧写、块内有帧号——对齐可核）。

## D5 测试与红态（红态全部请求级参数化，落点点名）

- 红态门控统一走**请求 args 附加字段**（`selftest` 参数，仅测试用，文档化），不落环境变量：
  - `selftest=wrong-src`：IMGUIContext 捕获 pass 喂错纹理（落点=捕获 pass 源选择分支）→ 特征断言判红；
  - `selftest=no-inject`：ui-action 注入点跳过（落点=注入函数入口）→ 驱动序列断言判红；
  - `selftest=stale-query`：ui-query 返回上一 tick 缓存（落点=查询采样）→ 同 tick 对账判红。
- **遮挡一致性改内容自证**（验收-001：两拍对比对恒错源恒真、置前撞禁令）：编辑器被遮挡时拍一张，PNG 解码后**特征采样对已知期望**——SceneView 区绿底 (0,128,0)/红三角 (255,0,0)（editor-imgui-shell 规范写死色）、资产面板区页头非纯色。壳内容是静态的（三角不动画、资产树静态），无需前台参考图，零置前。
- `TestEditorAgentControl` 独立进程用例（docs/testing.md 独立用例清单登记，不进全量顺序跑），注册 --list/--test/testing.md 三处 + 本 change 回归清单。

## D6 风险

- 镜像捕获同步：复用 present 证明的 fence 等待模式。
- WIC 产品化：png_wic 从 spike 提炼进 CefWebView 或 IMGUIContext 侧（实现时定点，证据记录）；往返自校验=编码后 WIC 解码逐字节比对。
- 协议 args 扩展是形状变更：三侧镜像 + 字段表比对判据兜底。
