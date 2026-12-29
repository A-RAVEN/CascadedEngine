# Packages/RuntimeUI（独立可选运行时 GUI 包）

基于 MIT 协议的 **RmlUi 6.0 + FreeType**，零浏览器内核、零 JS 引擎、零默认引擎构建耦合，仅通过引擎公开 `ViewportFrame.Graph` / `RenderPass` 契约录制透明混合叠层（Vulkan 与 D3D12 双后端一致）。

## 支持的 RCSS（RmlUi 6.0）常用能力速查

编写 `.rml` / `.rcss` 时请遵循以下 RmlUi 6.0 支持范围（不支持的属性会通过 `RuntimeUiContext.Diagnostics` 上报诊断警告）：

- **重要提示（无浏览器默认样式表 & 字体名）**：RmlUi 不附带 HTML 浏览器 UA 样式表，请务必在 `.rcss` 顶部显式声明块级元素（如 `body, div, button, input { display: block; } span { display: inline; }`）以及 `<input type="range">` 内部的 `sliderbar { display: block; width: 14px; height: 16px; }`；字体推荐写 `font-family: sans-serif;`（调用 `TryLoadDefaultSystemFonts()` 或 `LoadFontFace(..., fallbackFace: true)` 时会自动注册 `"sans-serif"` 别名支持中英文）。
- **布局**：`display: block | inline | inline-block | flex | inline-flex | none`、`flex-direction`、`justify-content`、`align-items`、`gap`、`position: relative | absolute | fixed`、`top/right/bottom/left`、`width/height/min-*/max-*`（`px` / `%` / `vw` / `vh` / `dp`）、`margin`、`padding`、`overflow: hidden | auto | scroll`。
- **视觉与装饰**：`background-color`（注意 `rgba(r, g, b, a)` 中 `a` 在 RmlUi 中支持 `0..255` 整数或 `0..1` 浮点）、`border`（写法如 `border: 1px #4488ff;` 无需 `solid` 关键字）、`border-radius`、`opacity`、`box-shadow`、`decorator: image(...) | ninepatch(...) | linear-gradient(...)`、`transform: translate(...) scale(...) rotate(...)`。
- **交互与状态**：`pointer-events: none | auto`（HUD 根 `body` 推荐设为 `pointer-events: none`，交互面板/按钮设为 `pointer-events: auto`）、`:hover`、`:active`、`:focus`、`:checked`、`transition`、`@keyframes`。
- **MVVM 数据绑定（无 JS，强类型轮询队列）**：
  - 节点挂载模型：`<body data-model="hud">`
  - 文本插值：`{{ speed_text }}`
  - 条件显隐：`data-if="is_paused"`、`data-class-active="is_grounded"`
  - 双向输入：`<input type="range" min="0" max="1" step="0.02" data-value="master_volume" />`
  - 动作触发：`<button data-event-click="resume('btn')">继续</button>`
- **明确不支持的 Web 特性**：`display: grid`、`backdrop-filter`、`<script>` JavaScript、SVG/Canvas/Video 标签。
