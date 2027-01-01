# Design: Unify Background Non-Activating Interactive Channel & Dynamic On-Demand CJK Glyph Atlas (`ED-11`)

## Context

- `WindowSystem` 已提供零 CodeGen 变更的公开原生接口：`WindowInputEndpoint::SetSyntheticInputIsolated(bool)` 与 `IWindowEnumeration::SetNoActivateMode(bool)`，`CascadedEditor.exe` 与 `Tools/check_editor_launcher.py --interactive` 已在 Vulkan/D3D12 双后端 13/13 验证全程零抢焦点。
- `CascadedPlayer.exe`（`Player/Main.cpp`）已有完整的 `CommandBus`（受 `PlayerManifest.json` `profile` 与 `--enable-command-bus` 门控）与 `--screenshot` 离屏截图路径，但尚未接入 `--no-activate` / `--background-input`、`input.*`/`window.state`/`player.screenshot` 命令，导致 `Tools/check_standalone_player.py --interactive` 仍需抢占前台桌面。
- `IMGUIContext` 使用 Dear ImGui `1.91.6` 静态 `ImFontAtlas`，目前仅在 `Initialize()` 烘焙 `GetGlyphRangesChineseSimplifiedCommon()` + 硬编码 `kEditorUiExtraGlyphs`，任何范围外汉字（尤其是用户自定义实体/场景/项目名）都会显示为 `?`。

## Goals / Non-Goals

- **Goals**:
  1. `CascadedPlayer.exe` 对称支持显式门控 `--no-activate` / `--background-input` 与 `input.*` / `window.state` / `player.screenshot` 命令（默认 `release` 启动 0 暴露、0 管道），使 `Tools/check_standalone_player.py --interactive` 默认零抢焦点通过双后端全部交互用例（WASD+Space 移动、HUD 点击、Esc 暂停菜单、滑块拖动、窗口缩放/最小化/恢复、WM_CLOSE）。
  2. 为 `WindowSystem` 后台输入隔离补齐自动化回归测试（验证隔离态屏蔽 OS 伪事件、合成键鼠正确驱动 `IWindow` 查询与 `ButtonTransitions`）。
  3. 在 `IMGUIContext` 实现按需动态 CJK 字形图集（UTF-8 非 ASCII 码点登记 → 下一帧 `NewFrame()` 前有界重建 → 同帧 `GPUGraph` 上传新 `m_Fontimage`），彻底消除手维护 `kEditorUiExtraGlyphs` 清单及运行时 `?` 缺字，并通过双后端 GPU 像素读回测试验证。
- **Non-Goals**:
  - 不升级 Dear ImGui 到 1.92，不引入 FreeType 外部二进制依赖。
  - 不修改 `CA_BIND()` 绑定锁文件（`interface-ids.lock` / `binding-methods.lock` 零变更）。
  - 不在 `release` 默认独立发布包中自动开启 Named Pipe 或后台输入命令（`--background-input` 必须显式传入，与 `CLI-01` 发布安全门控完全一致）。

## Decisions

### D1. `CascadedPlayer` 后台非激活交互通道与按需窗口截图命令
- **CLI 参数与安全门控真值表（与 `CLI-01` 完全兼容）**：
  - `PlayerOptions` 新增 `bool noActivate = false;` 与 `bool backgroundInput = false;`：
    | 启动条件 | 非激活窗口 (`SetNoActivateMode`) | 合成输入隔离 (`SetSyntheticInputIsolated`) | Named Pipe | `input.*` / `window.state` / `player.screenshot` |
    | --- | --- | --- | --- | --- |
    | `release` 默认无参 | 否 | 否 | 否 | 不注册 |
    | `--no-activate` | **是** | 否 | 保持原门控（不改） | 不注册 |
    | `--enable-command-bus` | 保持原行为 | 否 | **是** | 不注册 |
    | `--background-input` | **是** | **是** | **是** | **注册** |
  - `development` profile 保持既有自动开启 Named Pipe 规则不变；新增输入与截图命令（`input.*`、`window.state`、`player.screenshot`）严格仅在显式传入 `--background-input` 时注册；默认无参 `release` 仍保持零 Named Pipe 与零后台输入暴露。
- **主窗口隔离时机**：
  - `CascadedPlayer` 的主游戏窗口由托管侧 `GameSession` 通过 `IWindowSystem::NewWindow` 创建；因为 `SetNoActivateMode(true)` 设在 `WindowSystem` 层，窗口创建瞬间即自动以 `GLFW_FOCUSED=false` + `HWND_BOTTOM`/`SWP_NOACTIVATE` 创建，零抢焦点；
  - `Player/Main.cpp` 在主循环探测到首个窗口（经 `IWindowEnumeration::GetWindow(0)`）时立即对该窗口调用 `WindowInputEndpoint::SetSyntheticInputIsolated(true)` 并缓存其指针（窗口重建或关闭时自动跟随最新活窗）。
- **`player.screenshot` 命令（用于后台交互像素验证）**：
  - `check_standalone_player.py --interactive` 目前使用 `capture_window_client_rgb`（Win32 `BitBlt` 抓屏，窗口被遮挡时会抓到前景窗口像素！）；
  - 既然引擎已有原生 `CRenderBackend::Readback` 与窗口最后呈现纹理（或托管 `GameSession` 呈现目标），在 `--background-input` 模式下通过 `player.screenshot` 命令直接从引擎渲染管线/窗口后台表面写出精确客户端 PNG 到指定路径，彻底摆脱对屏幕是否被遮挡的依赖！
  - `Tools/check_standalone_player.py --interactive` 增加 `--input-mode {background,foreground}`（默认 `background`），后台模式全程断言 `GetForegroundWindow()` 绝不切至 `CascadedPlayer.exe`。

### D2. `IMGUIContext` 按需动态 CJK 字形图集（ImGui 1.91.6 零依赖方案）
- **码点收集（零堆分配、ASCII 热路径零成本）**：
  - 在 `IMGUIContext` 维护：
    - `std::string m_CjkFontPath;`（在 `Initialize` 时探测保存的可用系统 CJK 字体路径，如 `msyh.ttc` / `simhei.ttf` / `simsun.ttc`）
    - `float m_FontSize;`
    - `std::unordered_set<uint32_t> m_ExtraDynamicCodepoints;`（已请求或已烘焙的额外码点，设硬上限 `kMaxDynamicGlyphs = 2048`，超出上限安全忽略并记日志，防止恶意输入 OOM）
    - `bool m_FontAtlasDirty = false;`
  - 提供内部公开方法 `IMGUIContext::EnsureUtf8Glyphs(std::string_view utf8)`（仅 `IMGUIContext` 与其自有实现 `ImGuiBinding` 调用，不暴露到 `IImGui` C# 绑定面，严守接口封装）：
    - 遍历字节：若 `byte < 0x80` 直接跳过；仅遇到多字节 UTF-8 序列时解码 `uint32_t cp`（跳过代理项与控制字符），用 `ImFont::FindGlyphNoFallback(static_cast<ImWchar>(cp))` 检查——仅在返回 `nullptr` 且未在 `m_ExtraDynamicCodepoints` 中且未达上限时插入并置 `m_FontAtlasDirty = true`。
  - `ImGuiBinding.h` 仅前向声明了 `class IMGUIContext;`（不完整类型，内联方法无法直接解引用 `m_Context`），因此严格复用既有 `SceneView` 模式：在 `ImGuiBinding.h` 声明私有成员方法 `void RegisterUtf8Glyphs(std::string_view utf8) const;` 并在 `IMGUIContext.cpp` 实现其向 `m_Context->EnsureUtf8Glyphs(utf8)` 的转发；`ImGuiBinding` 中所有接收显示文本的方法（`Begin`、`Button`、`Text`、`Checkbox`、`SceneView`、`InputFloat`、`Selectable`、`SeparatorText`、`InputTextOnEnter`、`InputText`、`ColorEdit`、`SliderFloat`、`SliderInt`、`TextWrapped`、`BeginMenu`、`MenuItem`、`BeginTopBar`、`BeginDragDropTextSource`、`ProgressBar`、`BeginTable`）在转发 `ImGui::` 前调用 `RegisterUtf8Glyphs(...)`，其中 `InputTextOnEnter` 还在 `ImGui::InputText` 返回后、清空临时编辑缓冲前登记新输入的文本字形。
- **帧前安全重建与同帧 `GPUGraph` 上传**：
  - 在 `IMGUIContext::UpdateIMGUI()` / `UpdateDockingFrame()` / `BeginFrameForTest()` 调用 `ImGui::NewFrame()` **之前**检查 `if (m_FontAtlasDirty)`：
    - 在安全点清空并重添默认字体 + CJK 合并字体（`GetGlyphRangesChineseSimplifiedCommon()` + `m_ExtraDynamicCodepoints`），调用 `io.Fonts->Build()` 生成新 RGBA32 像素数据（仍保持 RGBA32 + identity swizzle，杜绝白块回归！），记入待上传标志 `m_FontUploadPending = true` 及像素缓冲；
  - 在同帧的 `IMGUIContext::PrepareDrawData()`（遍历视口调用 `PrepareSingleViewGUIResources` 之前，对应 `IMGUIContext.cpp` 真实 `PrepareDrawData()`/`Draw()` 入口）：若 `m_FontUploadPending` 为真，直接在当帧 `GPUGraph` 上创建新 `GPUTexture`（复用 `ETextureFormat::E_R8G8B8A8_UNORM` + `eTransferDst | eSampled`），调用 `ScheduleData(...)` + `Finalize(..., eSampled)` 并替换 `m_Fontimage`（旧 `m_Fontimage` 由在途图 `shared_ptr` 自动保活至 GPU 完成，零悬空、零同步等待、零设备卡顿！），随后清空 CPU 暂存像素。
  - 同时记录重建次数与图集尺寸（`atlasW × atlasH`、额外码点数）供诊断与测试断言；稳态帧 `m_FontAtlasDirty == false`，零重建开销。

### D3. 红绿双态验证与防回归
- **动态 CJK 双后端 GPU 像素回归（`TestImGuiDynamicCjk`）**：
  - 在 `Test/GPUBackendTester/` 中使用明确不在 `GetGlyphRangesChineseSimplifiedCommon()` 内的生僻汉字（如 `饕餮鎏`，先断言首帧前 `FindGlyphNoFallback` 返回 `nullptr`！）；
  - 第 1 帧绘制含 `饕餮鎏` 的窗口触发 `EnsureUtf8Glyphs` 置脏，第 2 帧自动重建并同图上传字体纹理，第 3 帧读回 GPU 像素：
    - 断言 `FindGlyphNoFallback(0x9955)`（饕）、`FindGlyphNoFallback(0x992E)`（餮）、`FindGlyphNoFallback(0x938F)`（鎏）均非空且 `!= FallbackGlyph`；
    - 断言渲染出的像素与对照组 `"???"` 存在显著像素差异（非 `?` 回退，非白块），且 Vulkan 与 D3D12 双后端均通过！
- **保留热启动静态覆盖守卫**：`Tools/check_project_manager.py` 改为校验核心常用字基线 + 实测动态 CJK 能力正常，不再强迫开发者每改一句中文文案就去 `IMGUIContext.cpp` 手填字表。

## Risks / Trade-offs

- **首帧见新字时的 1 帧过渡**：某罕见汉字首次出现的那 1 帧仍按旧图集绘制，紧接着第 2 帧（约 16 ms 后）即刻以清晰真字形渲染。因常用简体 2500 字 + 常用标点已在启动时预烘焙，99.9% 常规 UI 第 1 帧即零闪烁，罕见字与用户自定义中文名在 1 帧内自动无感补齐且永久缓存，不会反复重建。
- **ImGui 字体图集尺寸上限**：2500 常用字 + 上限 2048 动态字在 16px 字号下约占 2048×2048 RGBA32（16 MiB）以内，远小于 Vulkan/D3D12 纹理上限；`m_ExtraDynamicCodepoints` 上限 `2048` 保证极端输入下内存完全有界。
