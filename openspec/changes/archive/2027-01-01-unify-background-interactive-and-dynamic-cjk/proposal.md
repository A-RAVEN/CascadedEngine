# Proposal: Unify Background Non-Activating Interactive Channel & Dynamic On-Demand CJK Glyph Atlas (`ED-11`)

## Why

1. **独立播放器交互门禁仍会抢占桌面焦点**：
   - `CascadedEditor.exe` 已落地零抢焦点后台输入交互通道（`WindowInputEndpoint::SetSyntheticInputIsolated`、`IWindowEnumeration::SetNoActivateMode`、`--background-input` + `input.*`/`window.state`），但 `CascadedPlayer.exe` 与 `Tools/check_standalone_player.py --interactive` 仍依赖系统全局 `SendInput` 与强置前窗口，且缺少针对 `WindowSystem` 后台输入隔离与零抢焦点的专项回归单测。
2. **ImGui 中文字形依赖手工维护静态字表（`docs/backlog.md` [2026-11-30] 长期挂账）**：
   - 当前 `IMGUIContext/IMGUIContext.cpp` 使用 `GetGlyphRangesChineseSimplifiedCommon()` + 手工维护的 `kEditorUiExtraGlyphs` 字符串清单（约 495 汉字）；任何未在列表中的汉字——无论是新增中文 UI 文案，还是用户自己命名的中文工程/场景/实体/资产名（如 `饕餮`、`鎏` 等常用范围外汉字）——都会渲染成 `?`，且每次改编辑器文案都要手工补字表并通过 `check_project_manager.py` 静态扫描。
   - 本仓 vendored Dear ImGui 为 `1.91.6`（静态 `ImFontAtlas`）；直接在 `IMGUIContext` 内部实现**按需动态字形追踪与帧前安全重建/同图上传**，即可在不升级 ImGui、不撑爆初始 2048 图集的前提下，彻底消灭手维护字表与运行时 `?` 缺字。

## What Changes

1. **将零抢焦点后台交互通道对称扩展到 `CascadedPlayer` 与专项回归**：
   - 在 `Player/Main.cpp` 增加显式门控参数 `--no-activate` 与 `--background-input`（仅在显式传入时启用 `SetNoActivateMode(true)`、`SetSyntheticInputIsolated(true)` 并注册 `input.*` / `window.state` / `player.screenshot` GPU 读回命令；**默认 `release` 无参启动保持零 Named Pipe、零输入注入命令、零行为变化**）；
   - 将 `Tools/check_standalone_player.py --interactive` 升级为默认 `--input-mode background`（复用与 `check_editor_launcher.py` 一致的后台非激活窗口操作与客户端坐标合成输入，全程断言 `GetForegroundWindow()` 绝不切至 `CascadedPlayer.exe`，同时保留 `--input-mode foreground` 可选切换）；
   - 补齐后台输入隔离专项单测（验证隔离开启后 OS 鼠标/焦点事件被屏蔽、合成事件正确更新 `IWindow` 状态与 `ButtonTransitions`、关闭后恢复正常 OS 路由）。
2. **`IMGUIContext` 按需动态 CJK 字形图集与同帧图上传**：
   - 在 `IMGUIContext` / `ImGuiBinding` 增加零堆分配的轻量 UTF-8 码点扫描（ASCII `< 0x80` 单分支快速跳过），自动记录首见但未在当前 `ImFont` 中烘焙的非 ASCII 码点（受有界容量上限保护，如最多追加 2048 个动态码点，防恶意超大文本撑爆显存）；
   - 若上一帧发现新缺字，在下一帧 `ImGui::NewFrame()` **之前**（无活跃 DrawList 时）用扩展后的码点集合重建 `ImFontAtlas` 并将新 RGBA32 字体纹理直接经当帧 `GPUGraph` `ScheduleData` + `Finalize(eSampled)` 上传（零额外同步 `ExecuteGraph`，旧字体纹理随 `shared_ptr` 在途保活自动释放）；
   - 保留 `GetGlyphRangesChineseSimplifiedCommon()` 作为零闪烁热启动基础集，清理过时的手工长字表维护负担，并记录图集尺寸/内存读数；
   - 在 `Test/GPUBackendTester/` 新增双后端（Vulkan & D3D12）`TestImGuiDynamicCjk` 真实像素读回回归（红态：渲染不在 common 范围的生僻汉字如 `饕餮鎏`；绿态：自动动态烘焙后 `FindGlyphNoFallback` 命中且 GPU 读回像素非 `?` / 非白块）；同步升级 `Tools/check_project_manager.py` 校验口径并关闭 `docs/backlog.md` `[2026-11-30]` 条目。

## Capabilities

### New Capabilities
- `background-interactive-and-dynamic-cjk`: 定义 `CascadedPlayer` 与 `CascadedEditor` 对称的零抢焦点后台交互通道契约（显式门控、release 零暴露、OS 输入隔离与零前台窃取断言），以及 `IMGUIContext` 按需动态 CJK 字形图集重建与双后端像素验证契约。

### Modified Capabilities
- （无：不改 `CA_BIND()` 公开绑定面，保持 `Tools/CodeGen/interface-ids.lock` 与 `binding-methods.lock` 零变更。）

## Impact

- **Affected Components**: `Player/Main.cpp`、`Tools/check_standalone_player.py`、`IMGUIContext/header/IMGUIContext/{IMGUIContext.h,ImGuiBinding.h}`、`IMGUIContext/IMGUIContext.cpp`、`Test/GPUBackendTester/`、`Tools/check_project_manager.py`、`docs/backlog.md`。
- **Binding & ABI Impact**: **0 changes** to `Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock`。
- **Risk**: 低——后台通道严格显式门控（默认关闭零开销）；动态字体重建严格在 `ImGui::NewFrame()` 前执行且旧纹理由 `shared_ptr` 保活，与既有 `GPUGraph` 同帧上传机制完全一致。
