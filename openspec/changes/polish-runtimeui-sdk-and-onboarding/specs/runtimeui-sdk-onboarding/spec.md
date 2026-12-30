# runtimeui-sdk-onboarding Specification

## Purpose

定义只读 Engine SDK 分发可选包 `RuntimeUI` 默认着色器与自包含接入文档、`cascaded_project.py` 选包资源自动落位、`RuntimeUiGpuRenderer` 离屏目标合成契约，以及外部独立工程仅凭只读 SDK 在 Vulkan/D3D12 双后端完成中文可交互 HUD 闭环的端到端验收标准。

## ADDED Requirements

### Requirement: RuntimeUI 默认着色器单一真相源与只读 SDK 自动分发

`Packages/RuntimeUI` MUST 维护包内默认着色器 `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang`（匹配 `RuntimeUiGpuRenderer.DefaultShaderPath = "Shaders/RuntimeUi"` 与参数块 `uiParams`）；`Tools/stage_engine_sdk.py` MUST 将该默认着色器随包打包至 `<SDK>/sdk/packages/RuntimeUI/resources/Shaders/RuntimeUi.slang` 并由 `audit_sdk()` 强制校验；`Tools/cascaded_project.py new` 在用户显式选择 `RuntimeUI` 时 MUST 将其复制到新建工程的 `CAResources/Shaders/RuntimeUi.slang`（不覆盖已有文件），未选择 `RuntimeUI` 的工程 MUST 保持零污染，且工具链 MUST NOT 对自绘 HUD、内存 RML 文档或自定义着色器路径增加硬性拦截。

#### Scenario: 仅凭只读 SDK 新建启用 RuntimeUI 的外部工程即具备默认着色器
- **WHEN** 使用已组装的只读 Engine SDK 执行 `cascaded_project.py new <dir> --name UiProbe --template 2d --packages RuntimeUI` 并构建
- **THEN** `<dir>/CAResources/Shaders/RuntimeUi.slang` MUST 自动就位且编译进 `CAAssets/{Vulkan,D3D12}ShaderLibrary.shLib`，不需回源仓库复制任何文件；同期未选择 `RuntimeUI` 的对照 2D 工程 MUST 不含 `RuntimeUi.slang` 与任何 `RuntimeUI` DLL

#### Scenario: 自绘 HUD 或自定义着色器路径不被误拦截
- **WHEN** 启用 `RuntimeUI` 的工程删除 `.rml` 文件（使用内存文档）或使用自定义着色器路径执行 `cascaded_project.py build` 与 `export_standalone.py`
- **THEN** 构建与导出 MUST 正常成功，不得因缺少磁盘 `.rml` 文件或默认着色器名而阻断

### Requirement: 自包含 SDK 接入文档与一致的渲染管线指引

仓库 MUST 提供入口一致的渲染与 RuntimeUI 接入文档：`docs/project-rendering.md` MUST 以 `RegisterGraph`（宿主提交、`frame.Graph`/`frame.Color`/`frame.Device`）为主路径并明确单列旧 `Register` + 手动 `SubmitGraph` 的适用边界；`Packages/RuntimeUI/README.md` MUST 提供从新建工程到导出的一页式可运行中文 HUD 接入示例（含中文字体加载、MVVM 浮点与动作绑定、`FeedViewportNavigation` 返回值与 `IsPointerOverInteractive`/`ModalOpen`/`BlocksGameplayInput` 语义辨析、资源释放与诊断排障表）；根 `README.md` MUST 提供导航入口；`Tools/stage_engine_sdk.py` MUST 将接入文档（`SDK-Quickstart.md`、`project-rendering.md`、`RuntimeUI.md`）打包至 `<SDK>/sdk/docs/` 并由 `audit_sdk()` 校验。

#### Scenario: 仅持有只读 SDK 目录即可查得完整接入说明
- **WHEN** 外部开发者或 Agent 在脱离源码仓库的只读 Engine SDK 目录内检查 `sdk/docs/`
- **THEN** `sdk/docs/SDK-Quickstart.md`、`sdk/docs/project-rendering.md` 与 `sdk/docs/RuntimeUI.md` MUST 全部存在且清晰给出 `RegisterGraph` 接入、`RuntimeUi.slang` 路径、中文滑块/按钮完整代码骨架与常见诊断排查

### Requirement: RuntimeUiGpuRenderer 离屏目标渲染重载

`RuntimeUiGpuRenderer` MUST 在保持既有 `RenderOverlay(ViewportFrame, RuntimeUiContext)` 签名与行为 100% 兼容的基础上，新增公开方法 `RenderToTarget(ViewportFrame frame, RuntimeUiContext context, ImageHandle targetColor, uint targetWidth, uint targetHeight, bool clearTransparent = true)`，按 `targetWidth × targetHeight` 计算像素投影与逐 DrawCall 裁剪并将 UI 渲染至指定颜色目标（`clearTransparent = true` 时即使当帧无绘制命令也清屏为透明黑 `(0, 0, 0, 0)`），以便项目对整层 UI 执行离屏后处理或投影合成。

#### Scenario: 离屏目标渲染并由后续 Pass 合成在双后端一致
- **WHEN** 在 Vulkan 与 D3D12 下调用 `RenderToTarget` 将 UI 绘制到项目自建离屏纹理（含空 UI 帧透明清屏），再在后续 Pass 采样合成到 `frame.Color`
- **THEN** 双后端 MUST 输出一致的预乘 Alpha 合成像素，且空 UI 帧后离屏纹理不残留上一帧旧像素

### Requirement: 外部只读 SDK 双后端中文可交互 HUD 端到端验收

`Tools/check_external_project.py` MUST 包含基于仓库外只读 Engine SDK 的端到端 RuntimeUI 验收：使用 `cascaded_project.py new --template 2d --packages RuntimeUI` 创建独立工程，按 `RegisterGraph` 接入含中文文本、按钮与可拖动滑块的 HUD，构建并导出便携式 `CascadedPlayer.exe` 后在 **Vulkan 与 D3D12 双后端**验证首帧非空画面（场景与 HUD 均可见、零着色器诊断错误）、滑块拖动与按钮重置的数据回写及玩法输入隔离、视口 Resize 后再交互、以及会话停止重开无重复回调，同时保持只读 Engine SDK 零写入不变式。

#### Scenario: 外部工程在 Vulkan 与 D3D12 独立播放器下完整通过首帧、交互与生命周期检查
- **WHEN** 在仓库外临时目录执行 `Tools/check_external_project.py`
- **THEN** `UiProbe` 在 Vulkan 与 D3D12 导出的 `CascadedPlayer.exe` 中均渲染出可见场景与中文 HUD 控件、滑块拖动更新绑定值与屏幕文本、点击重置同步恢复初始态、Resize 与重启会话后单次点击仅触发一次回调，且只读 SDK 目录快照变更数为 0
