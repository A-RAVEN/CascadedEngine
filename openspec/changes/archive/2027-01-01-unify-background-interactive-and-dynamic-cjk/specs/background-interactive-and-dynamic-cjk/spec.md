# background-interactive-and-dynamic-cjk Specification

## Purpose
定义 `CascadedPlayer` 与 `CascadedEditor` 对称的零抢焦点后台输入交互通道契约（显式门控、release 零暴露、OS 输入隔离与零前台窃取），以及 `IMGUIContext` 按需动态 CJK 字形图集与同帧图上传契约。

## ADDED Requirements

### Requirement: 独立播放器对称零抢焦点后台交互通道

`CascadedPlayer.exe` MUST 支持显式门控参数 `--no-activate` 与 `--background-input`，复用 `WindowSystem` 公开原生契约 `IWindowEnumeration::SetNoActivateMode` 与 `WindowInputEndpoint::SetSyntheticInputIsolated` 实现后台非激活运行与合成输入隔离：
- 单独传入 `--no-activate` MUST 启用非激活窗口创建而不改变既有 Named Pipe 门控；既有显式 `--enable-command-bus` 与 `development` 自动管道语义 MUST 保持兼容；仅在显式传入 `--background-input` 时同时启用非激活窗口、合成输入隔离、Named Pipe 并注册 `input.*`、`window.state` 与渲染管线直读 `player.screenshot` 命令；默认无参启动的 `release` 独立发布包 MUST 保持零 Named Pipe 暴露与零后台输入命令；
- 开启后台隔离模式后，窗口 MUST 忽略外部 OS 鼠标/键盘/失焦事件干扰，所有合成输入 MUST 经既有 `WindowInputEndpoint::QueueInput` 与 `DispatchInput` 路径驱动 `IWindow` 状态查询与 `ButtonTransitions`，且全程 MUST NOT 抢占 OS 前景窗口；
- `Tools/check_standalone_player.py --interactive` MUST 默认走后台非激活模式完成 Vulkan 与 D3D12 双后端全量交互验证（移动、HUD 交互、Esc 暂停、滑块、窗口缩放/最小化/恢复、关闭退出），并保留 `--input-mode foreground` 可选切换。

#### Scenario: 独立播放器在后台零抢焦点完成双后端全量交互与渲染读回验收
- **WHEN** 在 Vulkan 与 D3D12 双后端运行 `Tools/check_standalone_player.py --interactive`（默认 `--input-mode background`）
- **THEN** 导出并启动的 `CascadedPlayer.exe` 在整个测试期间 MUST NOT 成为 OS 前景窗口，全部 WASD/Space 移动、HUD 点击、Esc 暂停菜单、滑块拖动、窗口缩放与最小化/恢复断言 MUST 全部通过且干净退出（`rc=0`）；同时默认无参启动的 `release` 导出包仍保持零 Named Pipe 与零后台输入命令

### Requirement: IMGUIContext 按需动态 CJK 字形图集与同帧上传

`IMGUIContext` MUST 在保留常用简体中文启动基线的前提下，对通过 `ImGuiBinding` 传入的任意未烘焙 UTF-8 非 ASCII 码点实现自动按需收集、有界上限保护（防止恶意超大字符集 OOM）、帧前安全重建 `ImFontAtlas`（在 `ImGui::NewFrame()` 之前）以及通过当帧 `GPUGraph` 同图上传更新 RGBA32 字体纹理：
- 不再要求开发者手工把每个新增中文 UI 字符逐个追加到 `IMGUIContext.cpp` 的硬编码字表；
- 稳态下（无新增缺字码点）MUST 不触发任何图集重建或额外纹理上传；ASCII 路径 MUST 保持零堆分配；
- 对超出常用简体范围的生僻汉字（如 `饕餮鎏`）及运行时用户自定义的中文场景/实体/资产名称，在 1 帧动态重建后 MUST 在 Vulkan 与 D3D12 双后端渲染出真实字形（非 `?` 回退、非白块），且旧字体纹理无悬空访问或泄漏。

#### Scenario: 常用范围外生僻汉字在双后端自动动态烘焙并正确渲染
- **WHEN** 在 Vulkan 与 D3D12 双后端通过 `IImGui` 渲染包含 `GetGlyphRangesChineseSimplifiedCommon()` 未覆盖的生僻汉字（如 `饕餮鎏`）
- **THEN** 首帧触发码点登记，次帧在 `ImGui::NewFrame()` 前自动重建并经当帧 `GPUGraph` 上传新字体纹理；随后 `FindGlyphNoFallback` 对全部目标码点命中非回退字形，GPU 读回像素显著区别于 `"???"` 回退渲染且无白块或设备报错，后续稳态帧图集重建计数保持不变
