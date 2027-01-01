# GAME-01 (`add-third-person-action-vertical-slice`) 验证证据

- **验证日期**：2027-01-01
- **合并提交**：`c307a9e9`（含单趟 FK+IK+蒙皮修正 `d6cdba26` 与 `.montage` `Clip` 解码修正 `108f0fa7`）。
- **边界核对**：`Tools/CodeGen/interface-ids.lock`、`Tools/CodeGen/binding-methods.lock`、`Samples/PhysicsSandbox3D` 均零变动。

## 1. 双配置构建、封装守卫与单元测试
- `python build.py --config RelWithDebInfo` & `python build.py --config Debug` → 均 `BUILD SUCCESSFUL`；
- `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` & `--build-dir out/build/x64-debug` → 均 `0 violations`；
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release` & `-c Debug` → 全量 PASS（含 `ActionVerticalSliceTests` 状态机拓扑 0 告警、攻击被闪避打断必补发 `HitboxActive.End`、斜坡 `TwoBoneIK` 贴地精度、新旧 `PlayerInputSnapshot` 兼容）。

## 2. 双配置全四阶段端到端验收（`Tools/check_action_vertical_slice.py`）
`RelWithDebInfo` 与 `Debug` 双配置全 5 项均 PASS（Debug 验证层 0 报错）：
- **Stage 1（确定性构建 + 资产校验）**：`Samples/ActionVerticalSlice3D/build.py` + `check_assets.py --verify-artifact-hashes` → `artifact_entries=28, verified=28, errors=0, broken_refs=0`；
- **Stage 2（编辑器联调 + 内嵌 `anim-graph.html`）**：
  - SceneView PBR+阴影：`nonSky=0.629, hero=3399+, pillar=1565, dark/shadow=2745`；
  - `scene.play` → `anim.inspect`（JSON + Mermaid）→ `editor.panel.mode anim-graph`：`nodes=['Airborne', 'Any', 'Idle', 'Land', 'Locomotion']`, `1 个实体`, `panelDiff=25.4–26.4`, `externalBrowsers=0`；
  - `scene.stop` 后提供者安全注销（`count=0`）、场景无脏改；
- **Stage 3（`PKG-02`/`PKG-03` 双后端仓外裁剪导出）**：
  - `pruned=['Audio/UnusedSfx.aud', 'Materials/UnusedProp.mat', 'Models/.imported/UnusedProp/UnusedProp.mesh']`（3 项冗余资产全部剔除）；
  - `kept=40, files=81`，Vulkan/D3D12 双后端与全部引用闭包完整保留，零 `Scripting.Editor.dll` / WebView2 / `AssetArtifacts.json` 泄漏；
- **Stage 4（Vulkan & D3D12 双后端独立播放器实玩）**：
  - `headless`：`draws=3, skinned=1, shadow=1, hud=1, uiDraws=12, extraSubmits=0, structAllocs=0`；
  - `--no-activate --background-input`：`focus_stolen=0`, `slope=20.0deg`, `ikErr=0.00000`, `footsteps>=1`, `hitbox 2/2`, `interrupts=1`, `dodge 1/1`, `sfx attack=2 dodge=1`, `pauseToggles=2`, `uiDraws 12->18`, `moveBand=58–62`, `attackBand=34–40`, `dodgeBand=53–59`, `pauseCenter=88.5`；
  - 跨后端像素一致性：`headlessDiff=0.0, idleDiff=0.0, pauseDiff=0.238–0.461`。

## 3. 全量既有门禁与真前台桌面交互回归（复审修订后）
`GAME-01` 落地且完成复审修订（修复 `Samples/ActionVerticalSlice3D/build.py` `ensure_native_dll` 净构建/重编缺 `cmake --build`、`ActionAnimDriver.PlayAttack` 误增 `InterruptOnDodgeCount`、`ActionSliceAnimGraph.BuildStateMachine` 挂接 `Idle.anim`/`Jump.anim`、`blendPhase` 连续相位、`ActionSliceProject` 非试玩静默遥测及 `check_action_vertical_slice.py` 致命标记新增 `"Animation asset fallback in use"`）后，全量回归既有门禁全部 PASS：
- `python -B Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo` & `--build-dir out/build/x64-debug` → `0 violations`；
- `dotnet run --project Test/GameInputTests/GameInputTests.csproj -c Release` & `-c Debug` → 全量 PASS；
- `python -B Tools/check_forward_pbr.py --config RelWithDebInfo` & `--config Debug` → 双后端 9/9 PASS（`SkinnedBind=0.00, SkinnedRotate=0.00, SkinnedAlpha=0.00`）；
- `python -B Tools/check_skeletal_animation.py --config RelWithDebInfo` → 双后端 5/5 PASS；
- `python -B Tools/check_standalone_player.py --build-dir out/build/x64-relWithDebugInfo` → PASS（2D + 3D + 裁剪导出 + PKG-03 纯净）；
- `python -B Tools/check_action_vertical_slice.py --config RelWithDebInfo` & `--config Debug` → 双配置全 4 阶段 PASS（`headlessDiff=0.0, idleDiff=0.0`, Debug 验证层 0 报错）；
- `python -B Tools/check_editor_launcher.py`（静默门禁）→ PASS；
- `python -B Tools/check_editor_launcher.py --interactive --input-mode foreground`（真实前台桌面双后端 14 阶段）→ PASS（Vulkan & D3D12 均为 `7c2_embedded_cef_mode_switch=PASS, newBrowsers=0, 0 graph errors`）。

## 4. 关键态截图目视核验
已目视核验全部 6 张关键态截图：`editor-vulkan-sceneview-edit.png`（编辑器 PBR+阴影）、`editor-vulkan-cef-anim-graph.png`（底部停靠面板实时渲染 5 节点只读 SVG 状态机与活跃边高亮，零外部浏览器）、`player-vulkan-idle.png`、`player-vulkan-move.png`（20° 斜坡贴地 + HUD 显示 `IK 斜坡贴地 20.0°`）、`player-vulkan-attack.png`（挥剑动作 + 地面剑影随动作变化 + HUD 显示 `Montage AttackLight 1.00 | Hitbox 1`）、`player-vulkan-pause.png`（`Hitbox 0 | Interrupt 1` + 居中中文暂停弹窗）。
