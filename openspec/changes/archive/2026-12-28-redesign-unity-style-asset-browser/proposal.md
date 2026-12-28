## Why

现有资产浏览器（`EditorWeb/assets.html` + `EditorWeb/src/assets.ts`）采用单列折叠文本树样式，信息密度低、缺乏文件夹导航与视觉类型区分，且只能依赖零散详情按钮操作资产，与 Unity Project 窗口的直观体验差距较大。在 `ED-05` 补齐统一资源创建契约（文件夹、C# 脚本、场景、着色器、`[GameAsset]` 及扩展类型）、空目录枚举与受控重命名/删除/定位命令之后，需要参考 Unity 样式重构资产浏览器的布局、图标视图、面包屑与右键上下文菜单，让日常资源管理与脚本创建闭环顺手可用。

## What Changes

- **Unity 风格双栏资产浏览器 UI（`EditorWeb/assets.html` + `EditorWeb/src/assets.ts`）**：
  - **左栏目录树（`.browser-sidebar`）**：纯目录层级树（根项 `CAResources` + 各级文件夹 `<details data-path="...">`，包含 `ED-05` 返回的空文件夹及默认折叠的 `.shLib` 虚拟库目录），支持展开/折叠、点击切换当前浏览目录、以及右键目录弹出上下文菜单。
  - **顶部工具栏与面包屑（`.browser-toolbar`）**：左侧面包屑路径导航（`CAResources › Scenes`，支持逐段点击返回上级），右侧集成 `+ 新建` 快捷菜单、搜索过滤框 `#asset-filter`、视图切换按钮（`网格` / `列表`）、图标缩放滑块（网格卡片尺寸可调，默认适中）与 `#refresh-assets` 刷新按钮。
  - **右栏内容区（`.browser-content`）**：
    - 支持 **图标网格视图（默认）** 与 **紧凑列表视图** 无缝切换；
    - 为不同资产类型绘制清晰、高对比度的内联 SVG 矢量图标（文件夹、C# 脚本、场景、着色器、纹理/图片、模型、工程自定义 `[GameAsset]`、着色器模块与通用文件），告别纯文字列表观感；
    - 保留底部紧凑状态/详情栏（`#asset-count`、`#asset-details`、连接态指示），避免挤占主浏览视野。
  - **Unity 风格右键上下文菜单与内联命名交互**：
    - 在右栏空白区、左栏文件夹或右栏条目上右键弹出统一定位、不越出视口边界的上下文菜单：
      - `创建 (Create) ▸` 子菜单（动态渲染 `ED-05` `catalog` 返回的全部类型：文件夹、C# 脚本、场景、着色器、`[GameAsset]` 及包/工程自定义类型）；
      - 条目操作：`打开`（`.scene` 直接打开场景）、`重命名`（内联/轻弹输入校验并调 `asset-authoring: rename`）、`删除`（二次确认后调 `asset-authoring: delete`）、`在资源管理器中显示`（调 `asset-authoring: reveal`）。
- **既有契约与自动化回归 100% 兼容**：
  - 完整保留既有 DOM/交互契约（`#asset-tree`、`details[data-path]`、`.tree-file[data-path][data-kind][data-selected="1"]`、`#asset-filter`、`#asset-count`、`#asset-details`、`#refresh-assets`、双击 `.scene` 打开、拖拽 `.tree-file` 引用至 Inspector、`?assetV2=off-*` 测试门控），并升级 `Tools/check_editor_launcher.py --interactive` 与真桌面高分辨率截图人工目检确认 Unity 双栏与右键新建流程。

## Non-goals

- 不在本 change 中实现资产缩略图 GPU 离屏渲染（如 3D 模型实时预览球或贴图解码缩略图，后续可按需独立扩展）。
- 不实现跨文件夹拖拽移动文件及引用重写（依赖 `3D-08` 稳定资源身份）。
- 不新增 C++ 原生接口或修改 CEF 宿主协议传输层。

## Capabilities

### New Capabilities
- `unity-style-asset-browser-ui`: 定义 Unity 风格双栏资产浏览器交互契约（左栏目录树、右栏网格/列表视图与缩放滑块、面包屑导航、类型矢量图标、右键上下文 `Create` 子菜单与内联创建/重命名/删除交互），同时保持与既有测试 DOM 契约和拖拽引用链的完全兼容。

### Modified Capabilities
- `editor-asset-browser`: 将前端表现从「单列折叠路径+种类两列表」升级为「Unity 风格双栏目录树 + 图标网格/列表视图 + 右键上下文菜单」，保留 `AssetEntry` 两字段极简载荷、`#asset-filter` 过滤计数、`.shLib` 虚拟模块展开、`#asset-details` 按需详情与双击 `.scene` 打开等全部既有行为。

## Impact

- **前端（`EditorWeb/`）**：`EditorWeb/assets.html`（重构样式与双栏语义结构）、`EditorWeb/src/assets.ts`（双栏状态、面包屑、网格/列表与缩放控制、SVG 类型图标、动态右键菜单与内联创建/重命名/删除对话框）。
- **测试与门禁**：`Test/GPUBackendTester` 既有 `TestEditorImGuiShell`、`TestCefWebPanel`、`TestEditorAssetBrowser`、`TestEditorAgentControl`、`TestPhysicsSandbox3D` 双后端全绿；`Tools/check_editor_launcher.py --interactive` 新增双栏目录导航/视图切换/右键新建验证与真桌面高分辨率截图目检。
- **C++ / 绑定面**：零 C++ 改动，零绑定变更。
