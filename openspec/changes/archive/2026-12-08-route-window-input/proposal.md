## Why

编辑器已经可以操作场景和资产，但 ImGui 从 GLFW 回调接收输入，内嵌 CEF 又自行轮询 Win32 鼠标；资产搜索框的现有测试通过 DOM 写值，无法证明用户能用键盘和中文输入法完成搜索。现在接入第一个 C# 玩法动作，可以同时验证文本焦点、视口拖拽和游戏操作的归属。

## What Changes

- 编辑器和独立游戏共用有序的桌面键鼠事件。Windows 适配器保留事件送达的窗口，游戏会话按输入来源与本地玩家的分配关系接收已路由的设备变化。宿主分别管理键盘焦点、指针命中与拖拽捕获，处理窗口失焦、页签隐藏和目标销毁。
- 打通 Windows 上内嵌 CEF 资产搜索框的实体键盘与中文 IME。保留 ImGui 的文本控件、原生停靠和 SceneView 相机操作。
- 游戏会话维护本地玩家的动作状态。C# 游戏脚本通过当次更新上下文 `update.Input` 读取不可变快照。首批用物理 W 验证短按、切换场景时的持有连续性、失焦取消和工作线程读取。

## Capabilities

### New Capabilities

- `window-input-routing`：共享窗口事件、编辑器目标路由与 C# 玩法动作快照。

### Modified Capabilities

- `cef-webview`：扩展资产面板原生输入契约，覆盖焦点、键盘和 IME 组合、提交与取消。

## Non-goals

手柄和触屏、多人设备配对、可配置动作资产与重绑定界面、完整快捷键管理器、运行时 UI 框架、内嵌 Game View 和 Play Mode 生命周期留待后续。

## Impact

涉及 WindowSystem、IMGUIContext、CefWebView、托管编辑器、C# 玩法输入入口及其 CodeGen 绑定。沿用现有游戏窗口、场景相机、CEF 资产页和定向编辑器回归；真实输入法走显式桌面验收。
