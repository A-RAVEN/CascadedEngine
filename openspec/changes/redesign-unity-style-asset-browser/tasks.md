## 1. Unity 风格双栏结构、样式与矢量图标（`EditorWeb/assets.html`）

- [ ] 1.1 [US1] 重构 `EditorWeb/assets.html` 结构与暗色主题样式：建立与 ImGui 编辑器一致的配色，顶部单行工具栏（面包屑 `#asset-breadcrumbs`、`+ 新建` 按钮、`#asset-filter`、网格/列表切换按钮、缩放滑块、`#refresh-assets`），主体 `#asset-tree` 双栏布局（左栏 `.browser-sidebar` 目录树 + 右栏 `.browser-content` 网格/列表内容区），底部紧凑状态/详情条（`#asset-count`、`#asset-details`、`#connection-status`），以及自绘右键菜单与内联创建/重命名/删除确认浮层容器。

## 2. 双栏浏览、目录钻取与右键上下文菜单逻辑（`EditorWeb/src/assets.ts`）

- [ ] 2.1 [US1] 重构 `EditorWeb/src/assets.ts` 目录树与内容区渲染：
  - 合并文件条目衍生路径与 `list-assets.directories` 空目录渲染左栏 `<details data-path="...">` 目录树（保持 `.shLib` 默认折叠与折叠记忆不破坏既有折叠测试）；
  - 实现右栏图标网格（默认）与紧凑列表视图切换、CSS `--tile-size` 实时缩放滑块、按类型区分的内联 SVG 矢量图标、文件夹卡片双击钻取与面包屑逐段返回；
  - 完整保留 `.tree-file[data-path][data-kind][data-selected="1"]`、双击 `.scene` 打开、拖拽引用至 Inspector、`#asset-filter` 过滤计数、`#asset-details` 按需详情与 `?assetV2=off-*` 测试门控。
- [ ] 2.2 [US2] 实现网页内自绘右键上下文菜单与非阻塞内联浮层（严禁 `window.prompt`/`window.confirm`）：
  - 在空白区、左栏目录、右栏文件夹卡片与文件条目上弹出自动防裁切定位的右键菜单；
  - 按 `ED-05` `asset-authoring: catalog` 动态生成 `创建 (Create) ▸` 子菜单（文件夹、C# 脚本、场景、着色器、`[GameAsset]` 及扩展类型）并联动顶部 `+ 新建` 按钮；
  - 实现内联新建命名、重命名、二次确认删除与 `在资源管理器中显示` 交互，成功后自动刷新并选中目标条目，失败清晰展示服务端诊断。

## 3. 双门禁验收、真桌面视觉目检与全量构建

- [ ] 3.1 [US1] [US2] 验证双后端 `TestEditorImGuiShell`、`TestCefWebPanel`、`TestEditorAssetBrowser`、`TestEditorAgentControl`（含 `CreateMenuAsset.inc` 与 `ReferenceDrag.inc`）与 `TestPhysicsSandbox3D` 12/12 全绿（若 `CreateMenuAsset.inc` 依赖旧右键菜单选择器则同步平滑适配，绝不削弱断言）。
- [ ] 3.2 [US1] [US2] 升级 `Tools/check_editor_launcher.py --interactive`：在双后端真桌面门禁下验证新版 Unity 双栏资产浏览器的目录导航、视图切换与右键/新建流程（并确保结束前清理任何临时创建的测试资产保持 `Samples/PhysicsSandbox3D` 零污染），同时保存 `1280x720` 与最大化 `2560x1511` 截图并通过多模态读图人工目检确认布局清晰无裁切无重叠。
- [ ] 3.3 运行全量编译验证与修复：执行 `build.bat`（或 `python -B build.py --config RelWithDebInfo --render-fixtures`、`python -B build.py --config Debug --render-fixtures` 与 `python -B Samples/PhysicsSandbox3D/build.py`），若失败则分析并修复直到 `BUILD SUCCESSFUL`，并跑通 `CoreTests`、`GameInputTests`、`check_interface_encapsulation.py`、`run_gpu_regression.py` 及双配置静默门禁与双后端真桌面 `--interactive` 门禁，在 `evidence/verification.md` 记录完整实测结果。
