## Context

在 `ED-05` 补齐统一资源创建契约（文件夹、C# 脚本、场景、着色器、`[GameAsset]` 及包/工程扩展类型）、空目录枚举（`list-assets.directories`）和受控 `rename` / `delete` / `reveal` 能力之后，前端资产浏览器（`EditorWeb/assets.html` + `EditorWeb/src/assets.ts`）仍停留在早期的单列折叠文本列表形态。同时，仓库内既有大量自动化测试（`TestEditorImGuiShell`、`TestCefWebPanel`、`TestEditorAssetBrowser`、`TestEditorAgentControl`、`CreateMenuAsset.inc`、`ReferenceDrag.inc`、`CefPanelHost.cs`）依赖稳定的 DOM 契约（`#asset-tree`、`details[data-path]`、`.tree-file[data-path][data-kind][data-selected="1"]`、`#asset-filter`、`#asset-count`、`#asset-details`、`#refresh-assets`、`?assetV2=off-*`）。

本设计旨在把资产浏览器升级为真正美观、顺手的 **Unity Project 风格双栏资源浏览器**，同时严格保持与全部既有自动化测试和拖拽引用链 100% 兼容。

## Goals / Non-Goals

**Goals:**
- 参考 Unity Project 窗口（Two-Column Layout）重做 `EditorWeb/assets.html` 与 `EditorWeb/src/assets.ts`：
  - 左栏目录层级树（根 `CAResources` + 全部子目录及空目录 + 默认折叠的 `.shLib` 虚拟库）；
  - 顶部统一工具栏（可点击面包屑导航、`+ 新建` 菜单按钮、过滤输入框 `#asset-filter`、`网格 / 列表` 切换、图标缩放滑块、`#refresh-assets`）；
  - 右栏内容区（默认图标网格卡片视图 + 紧凑列表视图，每类资产具备清晰高对比度内联 SVG 矢量图标、文件夹卡片双击钻取）；
  - 底部紧凑状态与按需详情条（`#asset-count`、`#asset-details`、连接态徽章），避免大块空白或杂乱挤压；
  - 完整右键上下文菜单（`创建 (Create) ▸` 子菜单、`打开`、`重命名`、`删除`、`在资源管理器中显示`）与优雅的内联/轻弹窗命名交互（零浏览器原生 `window.prompt`/`window.confirm`，避免 CEF 离屏模式下原生对话框不可见或卡死）。
- 100% 保留既有 DOM 选择器与事件契约，零破坏既有 12/12 编辑器 GPU 套件与 `CefPanelHost` oracle。

**Non-Goals:**
- 不实现 GPU 实时 3D/纹理缩略图生成（本阶段使用清晰、按类型区分的内联 SVG 矢量图标）。
- 不实现跨文件夹拖拽移动文件及引用重写（留待 `3D-08`）。
- 不修改 C++ CEF 宿主代码或新增 `IImGui` 绑定方法。

## Decisions

### D1. Unity 双栏结构与既有 DOM 契约的无缝统一
- `#asset-tree` 作为双栏主容器（`display: grid; grid-template-columns: clamp(160px, 24%, 240px) 1fr;`），内部划分为：
  1. **左栏 `.browser-sidebar`（目录层级树）**：
     - 顶部根入口 `CAResources`（默认选中，代表浏览工程根目录）；
     - 下方递归渲染全部目录（合并文件衍生路径与 `list-assets.directories` 中的空目录），沿用 `<details data-path="<dirPath>"><summary>...</summary>...</details>`，从而原生兼容 `details[data-path="Shaders"] > summary`、`details[data-path="Models"] summary` 等既有折叠与右键点击断言！
     - 单击目录行高亮选中该目录并切换右栏浏览路径（`currentDirectory`），点击展开箭头仅切换折叠态；`.shLib` 虚拟库目录默认折叠（`open = false`），展开后即可浏览库内 `shader-module` 条目。
  2. **右栏 `.browser-content`（网格 / 列表内容区）**：
     - 当选中特定目录（如 `Scenes`、`Game` 或某 `.shLib`）时，优先展示该目录下的直接子文件夹卡片（双击进入）与直接文件条目；
     - **默认根视图与全量检索兼容**：在默认选中根 `CAResources` 且未钻入子目录时（或过滤激活时），右栏上方展示顶级子目录卡片，下方展示所有已展开目录中的可见 `.tree-file` 卡片/行（遵循左栏 `<details>` 展开态与 `.shLib` 默认折叠态），这样：
       - 用户打开编辑器一眼就能在右栏看到直观的目录卡片与工程核心资产卡片，点击左栏任意目录或双击任意文件夹卡片立刻按目录钻取并更新面包屑；
       - 同时既有自动化测试直接查询 `#asset-tree .tree-file[data-path="Models/Gold.mat"]` 或点击 `.tree-file[data-path="Shaders/FinalBlit.slang"]` 与 `details[data-path="Shaders"] > summary` 折叠计数全部 100% 命中，零脆弱特判！
       - 若用户在左栏折叠某目录（如 `Shaders`），右栏对应目录下的文件条目同步收起隐藏（符合折叠后可见叶子数下降的既有测试 oracle）。

### D2. 图标系统、网格缩放与视觉一致性
- 配色严格对齐现有 ImGui 暗色编辑器主题（底色 `#1e1f22`、侧栏 `#23252a`、卡片 `#2a2d33`、悬停 `#32363e`、选中高亮 `#2d5a88` 边框 `#4a90d9`、次级文字 `#9aa0aa`），彻底消除旧版简陋白框/生硬列表感。
- 为不同资产种类提供 Crisp 内联 SVG 图标（零外部图标字体或网络依赖，CEF 离屏 100% 即时渲染）：
  - `folder`（琥珀色文件夹）、`csharp-source`（绿色 C# 脚本徽章）、`.scene`（蓝色场景立方体）、`shader-source` / `shader-module`（紫色着色器棱镜）、`.png/.jpg/.tex`（青色图像）、`.obj/.fbx/.mesh`（橙色网格）、`declared` `[GameAsset]`（品红/金色自定义资产徽章）、未知 `file`（中性文档图标）。
- 网格视图支持通过右上角缩放滑块（`48px` ~ `112px`，默认 `76px`）实时调整 CSS 变量 `--tile-size`；滑块拉到最左端或点击「列表」按钮切至紧凑单行列表视图（图标 + 文件名 + 类型标签，信息整齐对齐）。

### D3. 非阻塞自绘右键菜单与内联命名/删除确认浮层
- **严禁调用浏览器原生 `window.prompt()` / `window.confirm()`**（CEF OSR 加速离屏模式下原生浏览器弹窗不受宿主管控且会破坏静默/交互门禁）。
- 所有右键菜单（`contextmenu` 事件）与创建/重命名/删除确认均在网页 DOM 内绘制（绝对定位 + 视口边界自动钳位，点击空白处或按 `Escape` 关闭）：
  - 右键菜单按目标动态组装：
    - **空白区 / 文件夹**：`创建 (Create) ▸`（按 `catalog` 的 `category` 分组渲染：`文件夹`、`C# 脚本`、`场景`、`着色器`、`[GameAsset]` 及包/工程扩展类型）、`刷新`、`在资源管理器中显示`（文件夹额外支持 `重命名`、`删除`）；
    - **文件条目**：`打开`（`.scene` 触发 `scene-asset-action: open`）、`创建 (Create) ▸`（在同目录新建）、`重命名`、`删除`、`在资源管理器中显示`。
  - 选择「创建」或「重命名」后弹出页面内轻浮层（预填 `defaultName` 或原文件名并自动聚焦文本输入，Enter 提交、Escape 取消），调用 `ED-05` 的 `asset-authoring` 命令，成功则自动刷新并高亮选中新建/改名后的条目，失败则在浮层与 `#asset-error` 清晰展示服务端诊断。
  - 选择「删除」弹出页面内二次确认浮层（显示将被删除的相对路径），确认后发送 `asset-authoring: delete`。
  - 兼容既有 `CreateMenuAsset.inc` 中按右键菜单 DOM 选择器测试的路径（保留 `.context-menu` / `[data-create-type]` / 表单提交语义或清晰迁移对应测试片段）。

### D4. 试玩只读态与拖拽引用保留
- 拖拽任意 `.tree-file` 至 Inspector 仍复用现有 `ReferenceDrag` 手势（`asset-authoring: drag`），不与文件夹双击或右键菜单冲突。
- 双击 `.scene` 卡片/行触发 `scene-asset-action: open`，双击文件夹卡片钻入该目录；`#asset-details` 在选中条目时保留完整字段与「打开场景 / 添加到场景」快捷操作按钮。

## Risks / Trade-offs

- **[Risk] CEF OSR 离屏渲染下右键菜单或子菜单靠近底部面板右下边缘时被裁切不可点** → **Mitigation**：菜单挂载后立即用 `getBoundingClientRect()` 对比 `window.innerWidth` / `window.innerHeight`，自动向左/向上翻转定位，保证所有菜单项 100% 留在可见区内。
- **[Risk] 既有 `GPUBackendTester` 资产浏览器用例（`TestEditorImGuiShell`、`TestCefWebPanel`、`TestEditorAgentControl`、`CreateMenuAsset.inc`）对 DOM 节点结构有精确依赖** → **Mitigation**：在 `ED-06` 中严格保留 `#asset-tree`、`details[data-path]`、`.tree-file[data-path][data-kind][data-selected="1"]`、`#asset-filter`、`#asset-count`、`#asset-details`、`#refresh-assets` 与 `?assetV2=off-*` 门控，并全量跑通双后端 12/12 编辑器 GPU 套件确认零回退。
- **[Risk] 底部资产浏览器高度较小时（如默认 1280×720 窗口下约 240px 高），若顶部栏和详情栏过高会挤占网格可视面积** → **Mitigation**：顶部工具栏压缩至单行 32px，底部状态+紧凑详情条单行/按需折叠，确保主双栏浏览区占据 ≥75% 面板高度，并在真桌面 1280×720 与最大化 2560×1511 双尺寸下人工目检截图。
