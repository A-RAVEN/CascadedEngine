## MODIFIED Requirements

### Requirement: 资产浏览器必须有视觉与读回验收且回归零差异

MUST 保持 `TestEditorAssetBrowser`、`TestEditorImGuiShell`、`TestCefWebPanel`、`TestEditorAgentControl` 双后端全绿，并确保双栏 Unity 风格前端保留 `#asset-tree`、`details[data-path]`、`.tree-file[data-path][data-kind][data-selected="1"]`、`#asset-filter`、`#asset-count`、`#asset-details`、`#refresh-assets` 等稳定 DOM 契约。MUST 通过真实桌面高分辨率截图人工目检核对底部 Unity 风格双栏资产浏览器（左栏目录树、右栏矢量图标网格/列表视图、面包屑工具栏及右键 `Create` 菜单）排版清晰无裁切无重叠。既有绑定产物 MUST 逐字节不变（本批不碰生成器/原生接口）。

#### Scenario: 用例清单与读回

- **WHEN** 跑 `GPUBackendTester.exe --list` 与双后端 `TestEditorAssetBrowser`、`TestCefWebPanel`、`TestEditorImGuiShell`、`TestEditorAgentControl`
- **THEN** 全部用例 MUST 通过；`list-assets` 条目与预置文件逐条一致、刷新新增可见、空根空态正常

#### Scenario: Unity 风格双栏与右键菜单真桌面视觉验收

- **WHEN** 在真实桌面下通过 `Tools/check_editor_launcher.py --interactive` 打开 `Samples/PhysicsSandbox3D` 并截取默认 `1280x720`、最大化 `2560x1511` 及打开右键/新建菜单状态的高分辨率截图，经多模态读图人工目检
- **THEN** 截图 MUST 清晰呈现 Unity 风格左栏目录树与右栏带矢量图标的内容网格、面包屑工具栏与 `+ 新建` / 过滤 / 视图切换控件，无文字重叠或菜单越界裁切

#### Scenario: 空根空态与刷新可见（视觉）

- **WHEN** 交互资源根覆盖开关 `CASCADED_EDITOR_ASSET_ROOT` 指向临时空目录打开编辑器；及向临时根新增一个数据型文件后点 `#refresh-assets`
- **THEN** 空根显示清晰空态文案（非错误）；刷新后列表立即出现新增条目；空根构造 MUST NOT 移动/删除用户资产文件

#### Scenario: 回归零差异

- **WHEN** 本批完成后执行双后端全量回归、`CoreTests`、`GameInputTests` 与绑定基线比对
- **THEN** 全量测试 MUST 通过，既有绑定产物与封装门禁零回归
