# Delta for editor-publish-settings-and-pruning

## MODIFIED Requirements

### Requirement: 工程级发布设置持久化与安全校验契约

工程根 `EditorProject.json` MUST 支持可选 `"publish"` 对象节，包含 `title`、`defaultScene`、`includedScenes`、`alwaysInclude`、`backends`、`defaultBackend`、`windowWidth`、`windowHeight`、`fullscreen`、`outputDir`、`pruneAssets` 以及可选的 `profile`（`"release"` | `"development"`，缺省 `"release"`）、`excludeAssemblies`、`includeModules` 与 `excludeModules` 字段；C# `EditorPublishSettings` 与 Python `Tools/export_standalone.py` MUST 采用一致的校验规则与优先级（显式 CLI 参数 > `EditorProject.json` `"publish"` > 根级 `EditorProject.json` > 内置默认值）。保存发布设置时 MUST 保留 `EditorProject.json` 内全部既有与未知顶层键及 `"publish"` 内未知键并原子落盘；任何越界路径、重解析点/符号链接、非法尺寸、`defaultBackend` 不属于 `backends`、非法 `profile`、含路径字符的非法剔除规则、试图将编辑器模块加入 `includeModules` 或将核心运行时加入 `excludeAssemblies`、同一模块同时出现在 `includeModules` 与 `excludeModules`、或将 `outputDir` 指向受保护目录/只读 Engine SDK/非导出非空目录的配置 MUST 被显式拒绝。

#### Scenario: 保存与往返读取含程序集剔除与 Profile 的发布设置且向后兼容旧配置
- **WHEN** ① 加载不含 `profile`/`excludeAssemblies`/`includeModules`/`excludeModules` 的既有 `EditorProject.json`；② 在编辑器或 C# API 中设置 `profile="development"`、`excludeAssemblies=["*.DebugTools"]`、`includeModules=["Profiler_Builtin"]` 后保存并交给 `export_standalone.py` 读取
- **THEN** ① 旧配置无损加载为默认 `profile="release"` 与空列表；② 新字段原子落盘且保留所有既有/未知字段，C# 与 Python 两侧解析结果 100% 一致

### Requirement: 编辑器内置发布设置弹窗与非阻塞流式进度

`ImGuiEditorShell`（位于 `Scripting.Editor.dll`）MUST 在顶部 `文件` 菜单提供「发布设置与打包...」（并保留既有「导出独立游戏」快捷入口复用已保存设置）。弹窗 MUST 允许编辑启动场景、窗口标题、分辨率（含常用预设）、全屏开关、目标后端/默认后端、发布配置（`release` / `development`）、引用闭包裁剪开关、`alwaysInclude`、`excludeAssemblies` 与 `includeModules` 列表及输出目录，并在校验失败时就地提示。点击「开始打包」后 MUST 在后台线程执行 `export_standalone.py` 并流式解析 `EXPORT_PROGRESS` 行更新进度与阶段文本，不得阻塞主线程或损坏当前场景，试玩或导出进行中 MUST 禁止并发启动第二个导出任务；完成后在弹窗与 `Console` 输出导出路径与裁剪摘要。弹窗全部新增中文字符 MUST 100% 覆盖于 `kEditorUiExtraGlyphs`。

#### Scenario: 编辑器配置发布 Profile 与程序集剔除规则并触发后台打包
- **WHEN** 开发者在「发布设置与打包...」弹窗中切换 `profile`、增删 `excludeAssemblies`/`includeModules` 条目并保存触发打包
- **THEN** 非法条目在前端校验栏即时提示且拒发导出；合法配置透传至 `export_standalone.py` 执行三通道静态依赖审计并流式回显进度，全部新增中文通过 `Tools/check_project_manager.py` 静态字形覆盖检查
