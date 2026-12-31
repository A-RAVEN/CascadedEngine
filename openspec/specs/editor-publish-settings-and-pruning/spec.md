# editor-publish-settings-and-pruning Specification

## Purpose
定义工程级发布设置持久化契约、基于引用闭包的运行时资产裁剪与报告机制，以及编辑器内置「发布设置与打包」可视化弹窗和后台流式进度反馈，使开发者能够在编辑器内可控配置发布参数并产出精简、零污染的独立游戏分发包。

## Requirements

### Requirement: 工程级发布设置持久化与安全校验契约

工程根 `EditorProject.json` MUST 支持可选 `"publish"` 对象节，包含 `title`、`defaultScene`、`includedScenes`、`alwaysInclude`、`backends`、`defaultBackend`、`windowWidth`、`windowHeight`、`fullscreen`、`outputDir`、`pruneAssets` 以及可选的 `profile`（`"release"` | `"development"`，缺省 `"release"`）、`excludeAssemblies`、`includeModules` 与 `excludeModules` 字段；C# `EditorPublishSettings` 与 Python `Tools/export_standalone.py` MUST 采用一致的校验规则与优先级（显式 CLI 参数 > `EditorProject.json` `"publish"` > 根级 `EditorProject.json` > 内置默认值）。保存发布设置时 MUST 保留 `EditorProject.json` 内全部既有与未知顶层键及 `"publish"` 内未知键并原子落盘；任何越界路径、重解析点/符号链接、非法尺寸、`defaultBackend` 不属于 `backends`、非法 `profile`、含路径字符或非法通配字符类（如 `[`/`]`）的剔除规则、试图将编辑器模块加入 `includeModules` 或将核心运行时加入 `excludeAssemblies`、同一模块同时出现在 `includeModules` 与 `excludeModules`、或将 `outputDir` 指向受保护目录/只读 Engine SDK/非导出非空目录的配置 MUST 被显式拒绝。

#### Scenario: 保存与往返读取含程序集剔除与 Profile 的发布设置且向后兼容旧配置
- **WHEN** ① 加载不含 `profile`/`excludeAssemblies`/`includeModules`/`excludeModules` 的既有 `EditorProject.json`；② 在编辑器或 C# API 中设置 `profile="development"`、`excludeAssemblies=["*.DebugTools"]`、`includeModules=["Profiler_Builtin"]` 后保存并交给 `export_standalone.py` 读取
- **THEN** ① 旧配置无损加载为默认 `profile="release"` 与空列表；② 新字段原子落盘且保留所有既有/未知字段，C# 与 Python 两侧解析结果 100% 一致

#### Scenario: 保存与往返读取发布设置且无损保留工程清单其他配置
- **WHEN** 工程 `EditorProject.json` 已包含 `schemaVersion`、`packages`、`artifactCache` 与自定义未知字段，用户在编辑器或 C# API 保存新的 `EditorPublishSettings` 后重新加载并交给 `export_standalone.py`
- **THEN** `EditorProject.json` 原子落盘且所有既有与未知字段 100% 保持原值；再次加载与 Python 端读取到的 `title`、`defaultScene`、`alwaysInclude`、`backends`、`windowWidth/Height`、`fullscreen`、`outputDir`、`pruneAssets` 完全一致

#### Scenario: 非法发布路径、非导出非空目录、越界尺寸与重解析点被统一拦截
- **WHEN** 传入 `defaultScene="../escape.scene"`、`alwaysInclude=["../secret"]`、`outputDir="CAAssets/out"`、`outputDir="Scripting/Game"`、`outputDir="."`、指向已有普通非空目录的 `outputDir`、`windowWidth=100`、`backends="vulkan"` 搭配 `defaultBackend="d3d12"`、或指向 Windows Junction 的输出目录
- **THEN** C# 校验与 Python 导出均 MUST 在执行任何文件拷贝或清理前显式报错拒绝，且不删除或修改目标目录与源工程任何文件

### Requirement: 基于引用闭包的确定性资产裁剪与报告

当启用裁剪（`--prune-assets` 或 `publish.pruneAssets == true` 且未传 `--no-prune-assets`）时，`Tools/export_standalone.py` MUST 以纯只读方式从入口种子（`defaultScene` + `includedScenes` + `alwaysInclude` 文件/目录前缀 + 所选后端 `.shLib` 与 `.shader-manifests`）出发，结合 `ASSET-06` GUID 索引与项目资产身份策略（覆盖内置与合法自定义结构化 `[GameAsset]` 扩展名）沿 `.scene`（子场景/网格/着色器/组件/脚本）、`.mat`/自定义 `[GameAsset]`、`.cue`/`.mix`（GUID 优先解析 `.aud`）与 `.rml`/`.rcss`（样式/图像/字体）递归计算可达资产闭包，仅将可达资产写入导出包的 `CAAssets/`，并在不污染源工程与导出包的前提下输出结构化裁剪统计（可选 `--report-json <path>`）。若任一显式种子路径缺失或越界，导出 MUST 立即失败并报清晰错误。

#### Scenario: 含未引用资产、自定义 GameAsset 及已移动 GUID 引用的工程精确瘦身并可双后端运行
- **WHEN** 工程 `CAAssets/` 同时包含主场景（含子场景、已移动 `.mesh` 与 `.aud` 的 GUID 引用、自定义 `embeddedHeader + assets` 资产如 `.dlg` → `.tex`、经 `alwaysInclude` 声明的 `.rml`/`.rcss`/字体与动态 `.cue`）以及若干未被引用的孤立 `.scene`/`.mesh`/`.tex`/`.aud`/`.cue` 文件，执行 `--prune-assets --report-json <report>` 导出并在脱离仓库目录以双后端零参启动 `CascadedPlayer.exe`
- **THEN** 导出包 `CAAssets/` 仅包含可达闭包内资产与所选后端 `.shLib`（0 个孤立未引用资产、0 个 `AssetArtifacts.json`、0 个源文件），已移动 GUID 引用的 `.mesh`/`.aud` 与自定义 `.dlg` 均通过预检、被准确保留并在导出副本中完成路径固化；`report-json` 准确记录 `keptCount`、`prunedCount`、`savedBytes` 与 `prunedAssets` 清单；源工程目录零修改；`CascadedPlayer.exe` 双后端渲染与退出码均为 0

#### Scenario: 有环引用安全终止且缺失显式种子 fail-closed
- **WHEN** ① 两个 `.scene` 或 `.rcss` 相互引用构成环路时执行 `--prune-assets`；② `defaultScene`、`includedScenes` 或 `alwaysInclude` 中指定不存在路径时执行 `--prune-assets`
- **THEN** ① 闭包计算 MUST 线性终止无死循环并正常导出；② 缺失显式种子 MUST 以非零退出码中止导出并指明缺失路径，不生成半成品导出目录

### Requirement: 编辑器内置发布设置弹窗与非阻塞流式进度

`ImGuiEditorShell`（位于 `Scripting.Editor.dll`）MUST 在顶部 `文件` 菜单提供「发布设置与打包...」（并保留既有「导出独立游戏」快捷入口复用已保存设置）。弹窗 MUST 允许编辑启动场景、窗口标题、分辨率（含常用预设）、全屏开关、目标后端/默认后端、发布配置（`release` / `development`）、引用闭包裁剪开关、`alwaysInclude`、`excludeAssemblies` 与 `includeModules` 列表及输出目录，并在校验失败时就地提示。点击「开始打包」后 MUST 在后台线程执行 `export_standalone.py` 并流式解析 `EXPORT_PROGRESS` 行更新进度与阶段文本，不得阻塞主线程或损坏当前场景，试玩或导出进行中 MUST 禁止并发启动第二个导出任务；完成后在弹窗与 `Console` 输出导出路径与裁剪摘要。弹窗全部新增中文字符 MUST 100% 覆盖于 `kEditorUiExtraGlyphs`。

#### Scenario: 编辑器配置发布 Profile 与程序集剔除规则并触发后台打包
- **WHEN** 开发者在「发布设置与打包...」弹窗中切换 `profile`、增删 `excludeAssemblies`/`includeModules` 条目并保存触发打包
- **THEN** 非法条目在前端校验栏即时提示且拒发导出；合法配置透传至 `export_standalone.py` 执行三通道静态依赖审计并流式回显进度，全部新增中文通过 `Tools/check_project_manager.py` 静态字形覆盖检查

#### Scenario: 编辑器配置并触发带裁剪的后台打包与并发互斥
- **WHEN** 开发者打开「发布设置与打包...」修改标题、分辨率、启用裁剪并添加 `alwaysInclude`，保存设置后触发打包，并在运行中再次尝试触发导出
- **THEN** 第二次并发触发 MUST 被安全拒绝并提示已有导出进行中；首次导出在后台流式更新阶段进度直至完成，主线程帧循环保持流畅，完成后状态栏与 `Console` 显示保留/裁剪统计且新界面全部中文字符通过 `Tools/check_project_manager.py` 静态字形覆盖检查
