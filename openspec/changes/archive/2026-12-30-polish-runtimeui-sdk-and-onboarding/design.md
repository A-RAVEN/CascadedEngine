# Design — SDK-01 (`polish-runtimeui-sdk-and-onboarding`)

## 1. Default `RuntimeUi.slang` Single Source of Truth & SDK Staging

### Canonical Source
- Create `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang` (verbatim premultiplied-alpha vertex/fragment shader matching `RuntimeUiGpuRenderer.DefaultShaderPath = "Shaders/RuntimeUi"` and `ParamBlockName = "uiParams"`).
- Keep `Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang` byte-identical to `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang`, and enforce byte-parity exclusively inside the in-repo `Test/RuntimeUI/RuntimeUiPackageTests/Program.cs` (never inside `Tools/check_assets.py`, which ships into external SDKs where `Packages/` and `Samples/` do not exist).

### SDK Layout Addition (`Tools/stage_engine_sdk.py`)
```
<SDK>/
  sdk/
    docs/
      SDK-Quickstart.md          (copied from docs/sdk-quickstart.md)
      project-rendering.md       (copied from docs/project-rendering.md)
      RuntimeUI.md               (copied from Packages/RuntimeUI/README.md)
    packages/
      RuntimeUI/
        Cascaded.RuntimeUI.dll
        CascadedRuntimeUiNative.dll
        resources/
          Shaders/
            RuntimeUi.slang
```
- Update `stage_engine_sdk.py` step 5 to copy `Packages/<pkg>/Resources/` → `sdk/packages/<pkg>/resources/` whenever a package has a `Resources/` directory (generic mechanism reusable by future optional packages!).
- Update `stage_engine_sdk.py` to stage `sdk/docs/` (`SDK-Quickstart.md`, `project-rendering.md`, `RuntimeUI.md`; deliberately excluding `Ecs.md` since `Ecs` is not in `SUPPORTED_PACKAGES`).
- Update `audit_sdk()` to require `sdk/packages/RuntimeUI/resources/Shaders/RuntimeUi.slang`, `sdk/docs/SDK-Quickstart.md`, `sdk/docs/project-rendering.md`, and `sdk/docs/RuntimeUI.md`.

### Project Scaffolding (`Tools/cascaded_project.py`)
- In `cmd_new()`: after copying the selected template (`empty` / `2d` / `3d`), for each package in `packages`:
  - Check for package default resources at `<sdk_root>/sdk/packages/<pkg>/resources/` (and repo-dev fallback `<sdk_root>/Packages/<pkg>/Resources/`).
  - Copy files under `resources/` verbatim with `shutil.copy2` (skipping symlinks, **never** running `TEXT_SUBST_EXTS` and **never** overwriting an existing file!) into `<target_dir>/CAResources/` preserving relative paths (e.g. `Shaders/RuntimeUi.slang` → `<target_dir>/CAResources/Shaders/RuntimeUi.slang`).
- Projects created WITHOUT `RuntimeUI` (e.g. `EmptyApp`, `TwoDApp`, `ThreeDApp`) receive ZERO `RuntimeUi.slang` files and ZERO RuntimeUI DLLs.
- No hard rejection is added anywhere for missing `.rml`, missing `RuntimeUi.slang`, or self-drawn HUDs.

## 2. `RuntimeUiGpuRenderer.RenderToTarget` Offscreen Overload

In `Packages/RuntimeUI/RuntimeUiGpuRenderer.cs`:
```csharp
public unsafe bool RenderOverlay(ViewportFrame frame, RuntimeUiContext context)
{
    ArgumentNullException.ThrowIfNull(frame);
    return RenderToTarget(frame, context, frame.Color, frame.Width, frame.Height, clearTransparent: false);
}

public unsafe bool RenderToTarget(
    ViewportFrame frame,
    RuntimeUiContext context,
    Gfx.ImageHandle targetColor,
    uint targetWidth,
    uint targetHeight,
    bool clearTransparent = true)
```
- **Contract & Safety**:
  - Validates `ArgumentNullException.ThrowIfNull(frame)`, `ArgumentNullException.ThrowIfNull(context)`, and `ArgumentNullException.ThrowIfNull(targetColor)`; returns `true` cleanly if `disposed || context.IsDisposed || targetWidth == 0 || targetHeight == 0`.
  - Uses `targetWidth` and `targetHeight` (instead of hardcoded `frame.Width` / `frame.Height`) for `invW`/`invH`, `ViewPort(0, 0, vpW, vpH)`, and scissor clamping `[0, vpW] × [0, vpH]` so offscreen targets of different resolution than the swapchain work accurately!
  - Uses `AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0f, 0f, 0f, 0f))` when `clearTransparent == true`, and `AttachmentConfig.Create(EAttachmentLoadOp.eLoad, EAttachmentStoreOp.eStore)` when `clearTransparent == false`.
  - When `nativeFrame.DrawCmdCount == 0` AND `clearTransparent == true`: still records an empty clear `RenderPass` on `targetColor` so downstream post-process/projection shaders sample clean transparent black `(0, 0, 0, 0)` instead of stale previous-frame UI pixels!
  - When `nativeFrame.DrawCmdCount == 0` AND `clearTransparent == false` (the `RenderOverlay` path): preserves current behavior (zero extra pass overhead).
  - Single-pass-per-frame-per-renderer invariant: `uniformSlots` are uploaded eagerly before `frame.Graph` executes, so document clearly that one `RuntimeUiGpuRenderer` instance records at most one UI pass per `Render(ViewportFrame)` frame (use separate renderer instances if rendering two distinct UI contexts in the same frame).
  - Zero C++ `CA_BIND` changes; strictly uses existing public `ViewportFrame.Graph` / `ViewportFrame.Device` / `ImageHandle` / `RenderPass` contracts (`AGENTS.md` encapsulation preserved).

## 3. Unified Documentation Architecture

1. **`docs/project-rendering.md`**:
   - Lead with `RegisterGraph(ViewportPurpose.Game, () => new MyPipeline())` where `Render(ViewportFrame frame)` records directly onto `frame.Graph` writing `frame.Color` via `frame.Device` and **must NOT** call `device.SubmitGraph` (host submits once).
   - Explicitly add a "旧入口与适用范围（`Register` + 手动 `SubmitGraph`）" section explaining that `frame.Graph`/`frame.Color`/`frame.Device` throw outside `RegisterGraph`, so `RuntimeUiGpuRenderer` and `GPUGraph` composition must use `RegisterGraph`.
   - Keep all links self-contained (avoid broken `../Samples/...` relative links when staged into `<SDK>/sdk/docs/project-rendering.md`).
2. **`Packages/RuntimeUI/README.md`**:
   - Section 1: **5 分钟外部 SDK 端到端快速上手**（`cascaded_project.py new --packages RuntimeUI` → 默认 `CAResources/Shaders/RuntimeUi.slang` 说明 → 完整可编译 C# `RegisterGraph` + `RuntimeUiContext` + `TryLoadDefaultSystemFonts()` + MVVM 浮点/动作绑定 + `SetViewport`/`FeedViewportNavigation`/`Update`/`RenderOverlay` + `Dispose` 骨架 + 最小中文 `.rml`/`.rcss` 示例 → `cascaded_project.py build` + `export_standalone.py`）。
   - Section 2: **输入路由语义辨析**（明确说明 `FeedViewportNavigation` 的布尔返回值仅表示本帧 `Esc` 边沿触发，玩法输入隔离应判断 `context.BlocksGameplayInput`（即 `context.ModalOpen || context.IsPointerOverInteractive`））。
   - Section 3: **离屏渲染与后处理合成**（演示 `RenderToTarget(frame, ui, offscreenImg, w, h, clearTransparent: true)` 并注明单渲染器实例每帧一次录制约束）。
   - Section 4: **常见诊断与排障表**（区分包未引用、Shader 未挂载 `frame.Diagnostic`、文档缺失、字体缺字、输入未转发五类现象与排查手段；强调入门代码切勿静默吞掉初始化异常）。
   - Section 5: 保留并衔接现有 RCSS 6.0 速查表。
3. **`docs/sdk-quickstart.md`** (copied to `<SDK>/sdk/docs/SDK-Quickstart.md`):
   - Self-contained guide for external developers/agents who ONLY have the staged Engine SDK directory: directory map, `cascaded_project.py new/build/info`, `export_standalone.py`, `CascadedPlayer.exe` flags, optional packages (`Math3D`, `Jolt`, `Audio`, `RuntimeUI`) and links to sibling docs in `sdk/docs/`.
4. **Root `README.md`**:
   - Add navigation rows for `docs/sdk-quickstart.md` (Engine SDK & 外部独立工程) and `Packages/RuntimeUI/README.md` (可选运行时 GUI).

## 4. Verification Strategy (Baseline → Fix → Dual-Backend E2E)

1. **Red Baseline Capture**:
   - Before code changes, confirm that staging SDK today omits `sdk/packages/RuntimeUI/resources/Shaders/RuntimeUi.slang` and `sdk/docs/`, and a fresh `--packages RuntimeUI` project built against the SDK fails `RenderOverlay` with `frame.Diagnostic = "RuntimeUI shader 'Shaders/RuntimeUi' is not mounted."`.
2. **Package & GPU Unit Tests (`Test/RuntimeUI/`)**:
   - Verify `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang` byte-parity with `Samples/PhysicsSandbox3D/CAResources/Shaders/RuntimeUi.slang` inside `Test/RuntimeUI/RuntimeUiPackageTests/Program.cs`.
   - Rebuild GPU fixture via `python Test/RuntimeUI/build_gpu_fixture.py --build-dir ...` and verify `RenderToTarget` on dedicated frames (Frames 3 & 4) in `RuntimeUiGpuFixture.cs` on BOTH Vulkan and D3D12 (offscreen texture cleared transparent, UI drawn via `RenderToTarget`, composited onto `frame.Color` using `Shaders/RuntimeUi` fullscreen quad, plus empty-UI-frame transparent clear asserting zero stale pixels).
3. **External Read-Only SDK Dual-Backend Verification (`Tools/check_external_project.py`, step `[7e/10]`, zero engine test hooks)**:
   - Verify `<SDK>/sdk/docs/{SDK-Quickstart.md,project-rendering.md,RuntimeUI.md}` and `<SDK>/sdk/packages/RuntimeUI/resources/Shaders/RuntimeUi.slang` exist in staged SDK.
   - Create `UiProbe` outside repo using ONLY `<SDK>/tools/cascaded_project.py new ... --template 2d --packages RuntimeUI` (and confirm existing non-UI `TwoDApp` does NOT have `RuntimeUi.slang` or UI DLLs).
   - Author a minimal Chinese HUD (`中文标题` + bound float readout + `<input type="range">` slider + `<button>` reset) using `RegisterGraph` + `RuntimeUiContext` + `RuntimeUiGpuRenderer` (with fail-fast diagnostics logging any shader/doc/font error instead of swallowing!).
   - Build `--backend all` and export via `export_standalone.py --backend all --engine-sdk <SDK>`.
   - Run 3 clean invocations of exported `CascadedPlayer.exe` on **BOTH `vulkan` AND `d3d12`** (zero engine runtime hooks):
     1. **First-frame visual check** (`--headless 2 --screenshot`): unmodified `frame.Navigation`; assert 2D scene remains visible AND HUD panel/control/Chinese glyph pixels are present (not blank, not scene-only, zero `frame.Diagnostic`).
     2. **Input round-trip & session restart** (`--headless 8 --screenshot`, `UiProbe`-private `UIPROBE_PROOF_FILE` env var): `UiProbe`'s `GameProject.cs` feeds real `ViewportNavigation` frames into `ui.FeedViewportNavigation(in nav)` to drag the slider, assert `BlocksGameplayInput` blocks underlying gameplay input while dragging, assert bound float value & rendered text change, click the reset button to restore initial value, then dispose and recreate `RuntimeUiContext` + `RuntimeUiGpuRenderer` and click reset again asserting single-fire callback (`resetCalls == 1`) and zero GPU leaks.
     3. **Real viewport resize** (`--width 960 --height 540 --headless 4 --screenshot`): verify actual `960×540` swapchain/viewport resize + re-interaction on both backends.
   - Confirm read-only Engine SDK zero-write snapshot invariant (`0 added / 0 removed / 0 modified`).
