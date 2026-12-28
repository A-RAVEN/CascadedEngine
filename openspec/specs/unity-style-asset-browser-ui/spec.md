# unity-style-asset-browser-ui Specification

## Purpose

规定编辑器底部资产浏览器的 Unity Project 风格双栏布局、面包屑导航、网格/列表视图与矢量图标、非阻塞 DOM 自绘右键菜单与内联创建/重命名/删除交互，以及与既有 DOM/拖拽/详情契约的兼容性。

## Requirements

### Requirement: Unity 风格双栏布局、面包屑导航与网格/列表视图

资产浏览器（`EditorWeb/assets.html` + `assets.ts`）MUST 采用 Unity Project 风格双栏布局：左栏展示可展开/折叠的目录层级树（含根 `CAResources`、`list-assets.directories` 返回的空文件夹及默认折叠的 `.shLib` 虚拟库目录），右栏展示当前上下文内容区。顶部工具栏 MUST 提供可点击面包屑路径、`+ 新建` 入口、路径过滤输入框（`#asset-filter`）、`网格 / 列表` 视图模式切换、图标缩放滑块与刷新按钮（`#refresh-assets`）。右栏 MUST 为不同资产类型渲染清晰的内联矢量图标，支持双击文件夹卡片钻取目录、单击面包屑返回上级，且在 `1280x720` 与最大化视口下布局整齐无重叠。

#### Scenario: 双栏目录钻取、面包屑返回与网格/列表视图切换

- **WHEN** 编辑器打开含多个子目录（如 `Game`、`Scenes`、`Shaders`）的工程后，用户在左栏点击 `Scenes` 旁的浏览按钮/双击目录（或右栏双击 `Scenes` 文件夹卡片），观察面包屑与内容区，再切换至列表视图、调节网格缩放滑块并点击面包屑根节点 `CAResources` 返回
- **THEN** 选中 `Scenes` 时面包屑显示 `CAResources › Scenes` 且右栏聚焦展示 `Scenes` 下资产（如 `Sandbox.scene`）；切至列表视图后以紧凑单行展示图标、文件名与类型；点击面包屑根节点返回根视图

#### Scenario: 空目录在双栏中可见且可钻入

- **WHEN** 通过新建文件夹在内容根下创建空目录 `EmptyScripts`
- **THEN** 左栏目录树与右栏目录卡片均立即显示 `EmptyScripts`，双击进入后显示友好空目录提示且支持直接右键新建文件

### Requirement: 网页内自绘 Unity 风格右键上下文菜单与内联创建/重命名/删除交互

资产浏览器 MUST 在左栏文件夹、右栏空白区及文件条目上支持右键弹出网页内自绘上下文菜单（自动钳位防止越出面板边界，严禁使用浏览器原生 `window.prompt`/`window.confirm`）。当宿主启用 `assetAuthoring` 能力时，右键菜单与顶部 `+ 新建` 入口 MUST 动态渲染来自 `ED-05` `asset-authoring: catalog` 的全部创建项（含 `文件夹`、`C# 脚本`、`场景`、`着色器`、`[GameAsset]` 及包/工程扩展类型），并支持对选中文件/文件夹执行内联命名创建、重命名、二次确认删除及在系统资源管理器中定位；所有操作失败时 MUST 在界面可见展示服务端错误文案。

#### Scenario: 右键新建文件夹与 C# 脚本并完成重命名和删除

- **WHEN** 用户在资产浏览器中右键选择 `创建 → 文件夹` 命名为 `MyGameplay`，钻入后右键选择 `创建 → C# 脚本` 命名为 `HelloBehavior`，随后右键该脚本执行重命名为 `HelloBehavior2` 并最终确认删除
- **THEN** 每步均通过 DOM 内联浮层提交至 `asset-authoring` 命令并成功刷新列表与选中态，新建的 `.cs` 文件在磁盘真实落盘，重命名与删除后列表即时同步，且全程零浏览器原生弹窗

#### Scenario: 右键菜单与既有资产交互契约共存

- **WHEN** 在新版双栏资产浏览器中双击 `.scene` 卡片、单击资产查看 `#asset-details`、在 `#asset-filter` 输入关键字过滤、折叠左栏 `Shaders` 目录，以及从右栏拖拽 `[GameAsset]` 条目至 Inspector
- **THEN** 全部既有契约（双击打开场景、按需详情加载与过期丢弃、过滤计数与清空还原、折叠态与可见条目数同步、拖拽引用与 `?assetV2=off-*` 测试门控）MUST 100% 正常工作
