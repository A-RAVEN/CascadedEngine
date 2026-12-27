# `add-3d-character-controller`（3D-13）验收记录

## 交付内容

1. **维度无关五动作玩法输入扩展（`Scripting/Managed/{GameInput.cs,GameSession.cs}`）**
   - `PlayerInputSnapshot` 新增 `MoveBackward`（`S`）、`MoveLeft`（`A`）、`MoveRight`（`D`）、`Jump`（`CA_KEY_SPACE = 32`），保留既有双参构造与单通道 `GameInput(source, forwardControl)` 100% 兼容，所有通道共享同一焦点目标切换与释放等待语义，宿主零 3D/物理依赖。
2. **可选 3D 角色控制器（`Packages/Jolt/CharacterController3D.cs`）**
   - 新增 `[SceneComponent("physics.character")]`（`CharacterMotor3D`）、`CharacterInput3D`、`CharacterState3D` 与 `CharacterController3D`：在 `JoltSceneWorld` 中维护 `PhysicsLayers.Character` 层的运动学胶囊体，经 `3D-12` `SweepCapsule`（忽略自身刚体）完成贴地探测、可通行斜坡切面投影行走、超限陡坡（> `MaxSlopeDegrees`）阻挡防攀爬、帧间跳跃锁存（防二段跳）、多轮扫掠滑动防穿墙、动态箱子有界水平冲量推动及试玩副本位姿写回（保留原始缩放与编辑文档隔离）。

## 验证结果

- **玩法输入单测（`Test/GameInputTests`）**：`dotnet run --project Test\GameInputTests\GameInputTests.csproj -p:NuGetAudit=false` → **PASS**（覆盖 5 动作独立边沿、短按、目标撤销释放及焦点重连需新按保护）。
- **Jolt 角色控制器物理验收（`Test/Jolt/Managed/NativeModuleTests`）**：
  - `Jolt 3D-13 character controller verified (jumpPeak=2.306m, 30vs120Hz=MATCH, cratePushDx=4.933m)`：覆盖空中下落落地、30° 可通行斜坡平滑爬升、65° 超限陡坡阻挡、跳跃顶点验证与空中禁止二段跳、30Hz 与 120Hz 渲染帧率经 `3D-10` 固定步长结果完全一致、推动动态箱子移动 4.933m、编辑文档零修改、释放后拒绝 `StepFixed` 及可回收程序集卸载（`collected=3`）。
- **双配置构建、核心单测、封装门禁与双后端 GPU 回归**：
  - RelWithDebInfo（`.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures`）与 Debug（`python build.py --config Debug --no-configure --offline-fetch --with-tracy`）：均 **BUILD SUCCESSFUL**，`CoreTests.exe` **PASS**，`check_interface_encapsulation.py` **0 violations**，`EMPTY_NO_JOLT=PASS`。
  - `TestEditorAgentControl`（Vulkan & D3D12）：**PASS**；`run_gpu_regression.py`：Vulkan 16/16 + D3D12 16/16 **PASS**。
