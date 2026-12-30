# Packages/RuntimeUI（独立可选运行时 GUI 包）

基于 MIT 协议的 **RmlUi 6.0 + FreeType**，零浏览器内核、零 JS 引擎、零默认引擎构建耦合，仅通过引擎公开 `ViewportFrame.Graph` / `RenderPass` 契约录制透明混合叠层（Vulkan 与 D3D12 双后端像素一致）。

---

## 1. 外部 SDK 5 分钟快速上手（带中文、按钮与滑块的 HUD）

### 步骤 1：创建启用 `RuntimeUI` 的工程

```powershell
python "$sdk/tools/cascaded_project.py" new "$project" --name MyHudDemo --template 2d --packages RuntimeUI --engine-sdk "$sdk"
```

显式包含 `RuntimeUI` 后，脚手架会：
1. 在 `EditorProject.json` 与 `Scripting/Game/Cascaded.Game.csproj` 中启用 `RuntimeUI` 包（构建时自动引用 `Cascaded.RuntimeUI.dll` 并复制 `CascadedRuntimeUiNative.dll`）；
2. 自动将默认着色器拷贝至 **`CAResources/Shaders/RuntimeUi.slang`**（匹配 `RuntimeUiGpuRenderer.DefaultShaderPath = "Shaders/RuntimeUi"` 与参数块 `uiParams`）。

> 提示：如果工程改用自定义着色器路径、内存 RML 文档或自绘 HUD，均完全合法；可向 `new RuntimeUiGpuRenderer("Shaders/MyCustomUi")` 传入自定义路径。

### 步骤 2：在 `CAAssets/UI/` 下创建 `.rml` 与 `.rcss`（也可直接用内存字符串）

`CAAssets/UI/Hud.rcss`：
```css
body, div, button, input { display: block; }
span { display: inline; }
body {
    font-family: sans-serif;
    font-size: 16px;
    color: #f0f4ff;
    width: 100%;
    height: 100%;
    pointer-events: none;
}
#panel {
    position: absolute;
    left: 24px;
    top: 24px;
    width: 300px;
    padding: 14px;
    background-color: rgba(16, 24, 38, 220);
    border: 2px #4da6ff;
    border-radius: 6px;
    pointer-events: auto;
}
.title { font-size: 20px; margin-bottom: 10px; color: #ffffff; }
.row { display: flex; align-items: center; gap: 10px; margin-bottom: 10px; }
input.range { width: 180px; height: 20px; background-color: rgba(60, 80, 110, 220); }
input.range slidertrack { height: 20px; }
input.range sliderbar { display: block; width: 16px; height: 20px; background-color: #66ccff; }
button {
    width: 120px;
    height: 32px;
    line-height: 32px;
    text-align: center;
    background-color: #2c6fbb;
    color: #ffffff;
    border: 1px #88c4ff;
    border-radius: 4px;
}
button:hover { background-color: #3a86de; }
```

`CAAssets/UI/Hud.rml`：
```xml
<rml>
<head>
    <link type="text/rcss" href="Hud.rcss" />
</head>
<body data-model="hud">
    <div id="panel">
        <div class="title">中文控制台</div>
        <div class="row">
            <span>数值：{{ value_text }}</span>
        </div>
        <div class="row">
            <input id="gain-slider" type="range" min="0" max="1" step="0.05" data-value="gain" />
        </div>
        <button id="reset-btn" data-event-click="reset('btn')">重置</button>
    </div>
</body>
</rml>
```

### 步骤 3：通过 `RegisterGraph` 接线（初始化 → 输入 → 更新 → 叠层绘制 → 释放）

> **必须使用 `pipelines.RegisterGraph(...)`**（不要使用旧的 `pipelines.Register(...)`，也不要在 `Render` 内手动提交 `frame.Graph`）。详见 `project-rendering.md`。

```csharp
using System;
using System.Globalization;
using System.IO;
using Cascaded.RuntimeUI;
using Scripting.Generated.Graph;
using Scripting.Managed;

namespace GameScripts
{
    public sealed class GameProject : IGameScript, IProjectRendering
    {
        public void OnEngineReady() { }
        public void OnStart() { }
        public void OnUpdate(GameUpdateContext update) { }

        public void RegisterPipelines(RenderPipelines pipelines)
        {
            pipelines.RegisterGraph(ViewportPurpose.Game, () => new HudDemoPipeline());
        }
    }

    public sealed class HudDemoPipeline : IViewportPipeline
    {
        private RuntimeUiContext ui;
        private RuntimeUiDataModel model;
        private RuntimeUiGpuRenderer uiRenderer;
        private float gain = 0.5f;

        private void EnsureInitialized(ViewportFrame frame)
        {
            if (ui != null) return;

            // CAAssets 根目录：位于当前场景内容根，或独立播放器可执行文件旁的 CAAssets/
            string assetsRoot = frame.GetSceneSnapshot()?.ContentRoot;
            if (string.IsNullOrWhiteSpace(assetsRoot))
                assetsRoot = Path.Combine(AppContext.BaseDirectory, "CAAssets");

            ui = new RuntimeUiContext("game_hud", assetsRoot, (int)frame.Width, (int)frame.Height);
            // 自动加载系统简体中文字体并注册 "sans-serif" 别名；也可显式 LoadFontFace("Fonts/MyFont.ttf")
            if (!ui.TryLoadDefaultSystemFonts())
                throw new InvalidOperationException("未能加载中文字体：" + string.Join("; ", ui.Diagnostics));

            model = ui.CreateDataModel("hud")
                .BindFloat("gain", gain, next =>
                {
                    gain = next;
                    model.SetString("value_text", gain.ToString("0.00", CultureInfo.InvariantCulture));
                })
                .BindString("value_text", gain.ToString("0.00", CultureInfo.InvariantCulture))
                .BindAction("reset", _ =>
                {
                    gain = 0.5f;
                    model.SetFloat("gain", gain);
                    model.SetString("value_text", gain.ToString("0.00", CultureInfo.InvariantCulture));
                })
                .Seal();

            // 请勿静默吞掉缺失文档或初始化异常，以便开发期第一时间看到原因
            ui.LoadDocument("UI/Hud.rml", showImmediately: true, "UI/Hud.rcss");
            uiRenderer = new RuntimeUiGpuRenderer();
        }

        public bool Render(ViewportFrame frame)
        {
            EnsureInitialized(frame);

            // 1. 先绘制底层场景至 frame.Color
            frame.Graph.Rast(RenderPass.New(
                frame.Color,
                AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0.08f, 0.12f, 0.20f, 1.0f))));

            // 2. 同步视口尺寸 → 转发统一视口输入 → 推进 RmlUi 布局与事件队列
            ui.SetViewport((int)frame.Width, (int)frame.Height);
            bool escTriggered = ui.FeedViewportNavigation(frame.Navigation);
            if (escTriggered)
                ui.ModalOpen = !ui.ModalOpen;

            // 玩法/相机是否应忽略本帧输入，请检查 ui.BlocksGameplayInput（即 ModalOpen || IsPointerOverInteractive）
            bool blockGameplay = ui.BlocksGameplayInput;
            _ = blockGameplay;

            ui.Update(Math.Max(0.0, frame.Navigation.DeltaSeconds));

            // 3. 在同一 frame.Graph 末尾叠加 UI Pass（不手动提交 frame.Graph）
            return uiRenderer.RenderOverlay(frame, ui);
        }

        public void Dispose()
        {
            // 先释放 GPU 渲染器，再释放 RmlUi 上下文
            uiRenderer?.Dispose();
            uiRenderer = null;
            ui?.Dispose();
            ui = null;
        }
    }
}
```

### 步骤 4：双后端构建、导出与运行

```powershell
python "$sdk/tools/cascaded_project.py" build "$project" --backend all --engine-sdk "$sdk"
python "$sdk/tools/export_standalone.py" --project "$project" --output "$export" --backend all --engine-sdk "$sdk"
& "$export/CascadedPlayer.exe" --backend vulkan
& "$export/CascadedPlayer.exe" --backend d3d12
```

---

## 2. 输入路由语义与玩法隔离

- `bool escPressed = ui.FeedViewportNavigation(frame.Navigation)`：将引擎统一视口导航结构体中的指针移动、左键按下/释放、滚轮与 `Esc` 边沿转发给 RmlUi（因 `frame.Navigation` 是按值返回的属性，调用处请勿额外写 `in` 修饰符）。**其布尔返回值仅代表本帧是否触发了 `Esc`（`CancelPressed`）**，**不是**“所有鼠标事件是否被 UI 消费”。
- 玩法输入/相机隔离应使用：
  - `ui.IsPointerOverInteractive`：当前鼠标是否落在 `pointer-events: auto` 的非穿透 UI 控件上；
  - `ui.ModalOpen`：由业务层维护的模态菜单开关；
  - `ui.BlocksGameplayInput`：组合属性，等价于 `ui.ModalOpen || ui.IsPointerOverInteractive`。
- 建议将全屏 HUD 根 `body` 设为 `pointer-events: none;`，仅交互面板/按钮/滑块设为 `pointer-events: auto;`，避免透明空白区域阻断玩法操作。

---

## 3. 离屏目标渲染与后处理合成（`RenderToTarget`）

如果项目需要将整层 UI 先渲染到自建离屏 `GPUTexture`（例如做 CRT/全息投影/发光等后处理），再合成到 `frame.Color`，请使用 `RenderToTarget`：

```csharp
var offscreenHandle = Scripting.Generated.Bindings.GraphicsBackend.ImageHandle.FromGPUTexture(uiOffscreenTex);
// clearTransparent: true 会先将目标清为透明黑 (0,0,0,0)，即使当帧无 UI 绘制命令也不会残留上一帧像素
if (!uiRenderer.RenderToTarget(frame, ui, offscreenHandle, uiWidth, uiHeight, clearTransparent: true))
    return false;
// 随后在同一 frame.Graph 中添加自定义后处理/合成 Pass 采样 uiOffscreenTex 并写入 frame.Color
```

> **每帧单 Pass 约束**：同一个 `RuntimeUiGpuRenderer` 实例内部复用 uniform 上传槽，在单次 `Render(ViewportFrame)` 回调中**最多调用一次** `RenderOverlay` 或 `RenderToTarget`。若同帧需绘制两套独立 UI 上下文，请为各自创建独立的 `RuntimeUiGpuRenderer` 实例。

---

## 4. 常见诊断与排障清单

| 现象 | 排查方式与原因 | 解决建议 |
| --- | --- | --- |
| 编译找不到 `Cascaded.RuntimeUI` | `EditorProject.json` / `.csproj` 未启用 `RuntimeUI` 包 | 使用 `--packages RuntimeUI` 新建，或在 `<CascadedPackages>` 加入 `RuntimeUI` |
| `RenderOverlay` 返回 `false`，日志报 `RuntimeUI shader 'Shaders/RuntimeUi' is not mounted.` | 工程 `CAResources/Shaders/RuntimeUi.slang` 缺失或未用 `--backend all` 编译对应后端 `.shLib` | 从 `<SDK>/sdk/packages/RuntimeUI/resources/Shaders/RuntimeUi.slang` 复制到 `CAResources/Shaders/` 后重跑 `cascaded_project.py build --backend all` |
| 画面只有底层场景、看不到 UI 且无报错 | 业务代码捕获了 `LoadDocument` 异常后静默跳过，或 `.rml` 未放在 `CAAssets/` 下 | 打印 `ui.Diagnostics` 与 `ui.GetStats()`（`LastDrawCount` / `LoadedDocuments`），确认 `.rml`/`.rcss` 位于 `CAAssets/` |
| 中文显示空白或方块 | 未调用 `TryLoadDefaultSystemFonts()` / `LoadFontFace(...)`，或 RCSS 未设置 `font-family: sans-serif;` | 在 `LoadDocument` 之前加载字体并在 `body` 指定 `font-family: sans-serif;` |
| 控件看得到但点不动/拖不动 | 未调用 `FeedViewportNavigation`、未调用 `ui.Update(dt)`、或 `body` 与面板均为 `pointer-events: none` | 核对帧顺序：`SetViewport` → `FeedViewportNavigation` → `Update` → `RenderOverlay`，并将交互容器设为 `pointer-events: auto` |

---

## 5. 支持的 RCSS（RmlUi 6.0）常用能力速查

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
