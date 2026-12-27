# Verification Evidence: `edit-transforms-with-gizmos` (`3D-07`)

- **日期**：2026-12-27
- **红态基线**：实现前运行 `Test/Math3DTests` 与 `Test/GameInputTests` 新增用例均编译失败（`RED_BASELINE Math3DTests=1 GameInputTests=1`）；首批实现中 `center-origin-must-not-hit-shaft` 捕获平行视线轴杆透视缩短误命中，加入 `ForeshortenCosThreshold = 0.93f` 修复；`TestEditorAgentControl` 捕获鼠标移出视口未清空悬停高亮，补齐 `ClearHover()` 后转绿。
- **纯 CPU 与托管契约回归**：
  - `dotnet run --project Test/Math3DTests/Math3DTests.csproj -p:NuGetAudit=false`：`transform_gizmo_3d=PASS`、`Math3DTests: ALL PASSED`（平移/父子局部换算/取消恢复/中心不误抓/旋转/缩放/三模式叠加顶点）。
  - `dotnet run --project Test/Math3DTests/Math3DTests.csproj -p:NuGetAudit=false -- --negative`：`negative_wrong_order_detected=PASS`。
  - `dotnet run --project Test/GameInputTests/GameInputTests.csproj -p:NuGetAudit=false`：`PASS: ... RequestSelection and RequestTransformEdit guards`（回调外异常、Game 视口忽略、非有限忽略、`Preview → Cancel` 复原 Transform 与 `Dirty=false`、`Preview → Commit` 置 `Dirty=true`）。
- **构建与接口封装**：
  - `.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures` & `python build.py --config Debug --no-configure --offline-fetch --with-tracy`：双配置成功，绑定对账 0 不符（`SceneViewRect` ABI 零布局变动）。
  - `CoreTests.exe`（RelWithDebInfo 与 Debug）：全部通过。
  - `python -B Tools/check_interface_encapsulation.py`（双配置）：`PASS: 0 interface encapsulation violations`。
  - `Samples/Empty` & `Samples/TwoPass2D`：`EMPTY_AND_2D_NO_MATH3D=PASS`（零 `Math3D`/`Jolt` 引用与产物）。
- **双后端图形与编辑器交互回归**：
  - `GPUBackendTester.exe --backend vulkan --headless 2 --test TestEditorAgentControl`：退出码 0（红/绿/蓝三轴叠加像素可见、`+Y` 拖拽 `Esc` 取消不标脏且 `Level.scene` 字节不变、`+Y` 拖拽提交标脏并写盘且试玩隔离不破）。
  - `GPUBackendTester.exe --backend d3d12 --headless 2 --test TestEditorAgentControl`：退出码 0。
  - `python Tools/run_gpu_regression.py --exe out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe`：Vulkan 16/16 PASS，D3D12 16/16 PASS，0 可见窗 / 0 抢焦点。
