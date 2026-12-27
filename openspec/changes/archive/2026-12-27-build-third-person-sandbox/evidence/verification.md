# Verification Evidence: `build-third-person-sandbox` (`3D-14`)

- **日期**：2026-12-27
- **红态基线**：首次运行 `TestPhysicsSandbox3D` 时真实捕获 `Sandbox.scene` 使用 `"id"` 而非 v4 规范 `"type"` + `"version": 1`（`E_SANDBOX_OPEN` / `E_SCENE_EDIT`）；修正后双后端端到端通过。
- **项目侧独立构建与零引擎/2D 污染**：
  - `python Samples/PhysicsSandbox3D/build.py --build-dir out/build/x64-relWithDebugInfo`：0 警告 0 错误，产出 `out/samples/PhysicsSandbox3D/GameScripts.dll` + `CascadedJoltNative.dll`。
  - 引擎默认 `build.bat --no-configure --offline-fetch --with-tracy --render-fixtures` 与 Debug 构建均保持零 Jolt 耦合；`ENGINE_DEFAULT_AND_2D_NO_JOLT=PASS`（`Samples/Empty`、`Samples/TwoPass2D` 与 `render-fixtures/` 均零 Jolt/Math3D 泄漏）。
- **双后端图形、试玩物理与视觉验收**：
  - `GPUBackendTester.exe --backend vulkan --headless 2 --test TestPhysicsSandbox3D`：退出码 0（加载 9 实体、`dirty=0`、预览光照天空/地面/斜坡木箱/角色多色像素达标、试玩 60 帧后第三人称画面随物理步进变化、编辑器预览与磁盘 `Sandbox.scene` 零变动、两轮重复试玩首帧像素逐字节一致）。
  - `GPUBackendTester.exe --backend d3d12 --headless 2 --test TestPhysicsSandbox3D`：退出码 0，导出截图与 Vulkan 一致。
  - `dotnet run --project Test/PhysicsSandboxTests/PhysicsSandboxTests.csproj -p:NuGetAudit=false -- out/build/x64-relWithDebugInfo/bin/WorkerTestHost.dll out/samples/PhysicsSandbox3D/CascadedJoltNative.dll Samples/PhysicsSandbox3D/CAResources/Scenes/Sandbox.scene`：`PASS PhysicsSandboxTests (Sandbox.scene): pushCrateZ=-7.83, jumpPeak=2.40, rampPos=<10.7174635, 3.5550425, 1.5659794>, repeat=MATCH`。
- **全仓回归与封装**：
  - `CoreTests.exe`（RelWithDebInfo 与 Debug）：全部通过。
  - `python -B Tools/check_interface_encapsulation.py`（双配置）：`PASS: 0 interface encapsulation violations`。
  - `python Tools/run_gpu_regression.py --exe out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe`：Vulkan 16/16 PASS，D3D12 16/16 PASS，0 可见窗 / 0 抢焦点。
