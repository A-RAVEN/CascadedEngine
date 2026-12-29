# UI-01 (`add-optional-runtime-ui-package`) 验证证据摘要

- **日期**：2026-12-29
- **独立包原生构建与离线测试**：
  - `Packages/RuntimeUI`（`RmlUi 6.0` MIT + `FreeType VER-2-13-3` + `stb_image` 静态合并进单 DLL `CascadedRuntimeUiNative.dll`）构建成功（`out/runtimeui/Release/`）。
  - `out\runtimeui\Release\RuntimeUiNativeTests.exe`：3/3 全部 `PASS`（保留模式几何缓存 `draws=4, f1Uploads=5, f2Uploads=0`、Scissor 越界钳制与零面积过滤、FreeType CJK 字形图集纹理、MVVM 按钮点击与双向滑块 `sliderVol=0.9`、路径穿越拦截、非法 CSS 诊断捕获、多上下文 `2->1->0->1->0` 引用计数生命周期）。
- **独立包托管测试与示例构建**：
  - `Test/RuntimeUI/RuntimeUiPackageTests`：`PASS`（MVVM 与双向滑块、`ViewportNavigation` 输入隔离、`.rcss` 热重载与损坏样式诊断、`UiAssetCreators` `.rml`/`.rcss` 模板、`[SceneComponent("ui.document")]` 往返、重复 `Dispose` 与路径穿越拦截）。
  - `Samples/PhysicsSandbox3D/build.py`：`0 警告, 0 错误`（产出 `GameScripts.dll + CascadedJoltNative.dll + CascadedAudioNative.dll + CascadedRuntimeUiNative.dll`，并自动清理旧 `.cascaded/shader-reload` 缓存）。
  - `Test/RuntimeUI/build_gpu_fixture.py`：`0 警告, 0 错误`。
- **双后端离屏 GPU 像素读回测试**：
  - `GPUBackendTester.exe --headless 1 --backend vulkan/d3d12 --test TestRuntimeUiGpu`：双后端均 `PASS`（左上红块、右下蓝块无 Y 翻转、预乘 Alpha 半透明混合、Scissor 裁剪内外像素、裁剪后非裁剪洋红块规避 Vulkan 粘滞裁剪、中文 `中文UI` 抗锯齿字形、点击按钮零帧延迟青→橙变色；已目检 `runtimeui-gpu-frame1-vulkan.png` 与 `runtimeui-gpu-clicked-d3d12.png`）。
  - `GPUBackendTester.exe --headless 1 --backend vulkan/d3d12 --test TestPhysicsSandbox3D`：双后端均 `PASS`（含 `playStart2 == playStart1` 确定性与试玩隔离；已目检 `sandbox-play-start-1-vulkan.png` 与 `sandbox-play-start-1-d3d12.png` 确认半透明圆角 HUD + 中文排版 + 「菜单」按钮双后端一致）。
- **默认引擎构建隔离、封装与全量双门禁**：
  - `python build.py --config RelWithDebInfo --render-fixtures` & `Debug --render-fixtures`：全部成功，`out/build/*/bin/` 中 **0** 音频/运行时 UI DLL。
  - `CoreTests.exe`（双配置）、`GameInputTests`、`Tools/check_interface_encapsulation.py`（双配置 `0 violations`）、`Tools/check_assets.py --project Samples/PhysicsSandbox3D`（`files=18, metas=0, indexed_guids=3, errors=0`）：全部 `PASS`。
  - `Tools/run_gpu_regression.py`：Vulkan 16/16 + D3D12 16/16 `PASS`。
  - `Tools/check_editor_launcher.py` 纯净静默门禁（`RelWithDebInfo` + `Debug`）+ 真桌面 `--interactive --backends vulkan d3d12`：全部 `PASS`，并目检 `06_game_docked_before.png`（HUD 显示「地面」）、`07_game_docked_after.png`（跳跃后 MVVM 实时切换「空中」）与 `11_unity_asset_browser_context_menu.png`（右键「创建 · UI → RCSS Stylesheet / RML Document」）。
