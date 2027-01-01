# RENDER-02 (+ 编辑器 3A) (`add-skinned-forward-pbr-and-editor-preview`) 验证证据

- **验证日期**：2027-01-01
- **合并与主仓验收**：AliasAgent 1.9.3 隔离子群实现并独立审查通过后受控合回（`0105d3d6`），主仓补齐 3 项真机门禁修复（`check_forward_pbr.py` UTF-8 解码容错与静态字段顺序、`EditorService.cs` 解耦 CDP 开关与 60Hz `EmitReadings`、`CefPanelHost.AgentShellSnapshot` 暴露 `cef_panel_rect`）。
- **接口/绑定锁**：`Tools/CodeGen/interface-ids.lock` 与 `Tools/CodeGen/binding-methods.lock` 零变更；`Packages/Rendering` 零静态引用 `Cascaded.Animation`。

## 1. 双配置构建与封装守卫
- `python build.py --config RelWithDebInfo` → `BUILD SUCCESSFUL`（含 `EditorWeb` Vite 构建）
- `python build.py --config Debug` → `BUILD SUCCESSFUL`
- `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` → `PASS: 0 violations`
- `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-debug` → `PASS: 0 violations`

## 2. 单元测试与双配置双后端 GPU 蒙皮 PBR + 动态阴影验收
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release` & `-c Debug` → 全量 PASS（含 `RENDER-02 ForwardPbrSkinnedTests`、`RENDER-01`、`ANIM-01/02/03`）。
- `python -B Tools/check_forward_pbr.py --config RelWithDebInfo` & `--config Debug`（Vulkan & D3D12，Debug Validation Layer 0 报错）→ **9/9 全绿**：
  - `8/9`（蒙皮绑定 vs 旋转姿态 + 动态阴影 + 256→512→1024 缓冲 2× 扩容、稳态 `extraSubmits=0, structAllocs=0`）：`bodyDiff=112/95`, `shadowShift=178px`, `bindShadowLuma=45`, `rotShadowLuma=45`, `cutProbeShift=47px`, `cutShadowDiff=91`；
  - `9/9`（仅蒙皮投射体 + AlphaTest 蒙皮镂空阴影）：`holeGround=198`, `borderShadow=45`, `lit=198`；
  - **Vulkan / D3D12 像素一致性**：`SkinnedBind=0.00`, `SkinnedRotate=0.00`, `SkinnedAlpha=0.00`。
- `python -B Tools/check_skeletal_animation.py --config RelWithDebInfo` → **5/5 全绿**（双后端无回归）。

## 3. 编辑器双门禁与截图目视核验（复审修订后全量复跑）
- **静默门禁** `python -B Tools/check_editor_launcher.py` → `PASS`（含 `anim_graph_missing_503_and_assets_intact=PASS`、`TwoPass2D`/`PhysicsSandbox3D` 帧步调与零残留）。
- **真实前景桌面交互门禁** `python -B Tools/check_editor_launcher.py --interactive --input-mode foreground`（Vulkan & D3D12 双后端全 14 阶段真前台 `SendInput` + GPU 读回全部 PASS）：
  - `7c2_embedded_cef_mode_switch=PASS`（Vulkan & D3D12 均为 `animTitle='Cascaded 动画拓扑（只读）'`, `switchDiff=17.30`, `backDiff=17.30`, `treeFiles=27`, `newBrowsers=0`）；
  - `8_clean_exit_and_scene_intact=PASS`（`0 graph errors`，`PhysicsSandbox3D` 零脏改）；
  - 已目视核验 `14_cef_assets_before.png`、`15_cef_anim_graph.png`（Vulkan & D3D12 均在底部停靠面板清晰渲染暗色只读动画拓扑视图与「返回资产浏览器」按钮）、`16_cef_back_to_assets.png`（切回后资产树完整恢复）。
- **复审修订补强**：
  - `Scripting/Managed/Editor/PROTOCOL.md` 与 `EditorWeb/src/protocol.ts` 补齐 `set-cef-mode` / `anim-inspect` 三处镜像同步，`npm --prefix EditorWeb run build` (`tsc --noEmit && vite build`) 通过；
  - `ForwardPbrRenderer.BuildIdentitySkinStream` 改为零权重（无蒙皮网格遇非空 `CpuSkinMatrices` 仍严格走单位矩阵），`PbrCofactor3x3` 乘以 `sign(det)` 支持负缩放法线并归一化，均已写入 `ForwardPbrTests` 并通过双配置 `check_forward_pbr.py` 9/9 + `stage_engine_sdk.py` 着色器清单校验；
  - `ImGuiEditorShell.cs` `editor.panel.mode` 显式空串/空白 `mode` 统一回 `E_INVALID_ARG`（缺省/`null` 仍查询当前模式）。
