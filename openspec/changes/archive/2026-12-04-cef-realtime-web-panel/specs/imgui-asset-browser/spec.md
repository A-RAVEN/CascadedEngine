# imgui-asset-browser 规格增量（MODIFIED）

## MODIFIED Requirements

### Requirement: 资产浏览器 ImGui 窗必须显示真实资产树且可点走完整转发链

资产浏览器 ImGui 窗 MUST 显示真实 CAResources 资产树（30 条、顶层 Game/Images/Models/Shaders）。**转发链分两层（本 change 修订）**：
- **输入**（点击/滚轮/移动）：MUST 经 CEF 原生 `SendMouseClickEvent`/`SendMouseWheelEvent` 注入（坐标用主视口相对坐标系，含浮窗态换算）；MUST NOT 再走 WebView2 CDP `Input.dispatchMouseEvent` 合成输入。
- **oracle**（`details.open`/条目数/rects 等 DOM 读取）：MUST 经 CDP 读取（CEF 开 `--remote-debugging-port`，复用 AssetBrowserProbe 的读取链）；MUST NOT 要求 CEF 门面提供脚本求值。

纹理源 MUST 为 CEF 实时帧（`CefPanelHost`），MUST NOT 再经 WebView2 CapturePreview 快照。

#### Scenario: 点 Shaders 折叠走完整链

- **WHEN** 真实鼠标（SendInput 链）点击资产树 Shaders 节点
- **THEN** CEF 原生输入注入 → 页面折叠 → CDP oracle 读回 `details.open` 1→0；**红态：退回 WebView2 快照纹理或 CDP 合成输入判红**

#### Scenario: 实时帧可判

- **WHEN** 面板连续显示 ≥120 帧（D1a 动态测试页）
- **THEN** 帧计数器条纹连续前进（静态缓存帧无法伪造）；任何一帧纹理不更新 MUST 显式报错，MUST NOT 静默显示旧帧
