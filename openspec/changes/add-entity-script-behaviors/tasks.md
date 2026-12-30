# Tasks — SCRIPT-01 (`add-entity-script-behaviors`)

## 1. 红态基线验证
- [ ] 1.1 确认当前 `Entity` 与 `SceneCodec` 无实体行为脚本挂载字段，Inspector 仅支持 `[SceneComponent]` 数据组件，无法直接挂载可执行 `OnStart`/`OnUpdate` 的自定义 C# 实体脚本。

## 2. 实体行为脚本契约、发现注册与序列化
- [ ] 2.1 新增 `Scripting/Managed/Scene/EntityBehavior.cs`：定义 `EntityScriptAttribute`、`InspectableAttribute`、`EntityBehavior` 基类（`OnStart`/`OnUpdate`/`OnFixedUpdate`/`OnDestroy` 与组件/同实体行为访问器）以及 `EntityScriptData` 与 `EntityBehaviorRegistry`（支持 `bool`/`int`/`float`/`string`/`Vector3`/`enum` 字段元数据、默认值采样、冲突 ID 拒绝与 `Retire()` 清理）。
- [ ] 2.2 在 `Scripting/Managed/Scene/Scene.cs`（含 `Entity.Snapshot()` 深拷贝 `Scripts`）、`SceneCodec.cs`（`hasV5` 计入 `Scripts`、空集合不写出以保持既有 `.scene` 字节兼容、未知脚本/字段无损保活）与 `SceneInstancing.cs` / `SceneInstanceLink.cs` 接入纯加法 `Entity.Scripts` 序列化及 `SceneInstanceOverrides.Script`/`ScriptRemoved` 覆盖联动（`MarkOverride` / `SyncEntityFromSource` / `ApplySingleOverrideToSource`）。
- [ ] 2.3 在 `Scripting/Managed/GameScriptVersion.cs` 与 `GameAssembly.cs` 自动发现并注册 `EntityBehavior` 派生类至版本隔离的 `EntityBehaviorRegistry`，并在换代 `Retire()` 时彻底清理防止 ALC 泄漏。

## 3. 统一运行时调度（试玩与独立播放器）与编辑器集成
- [ ] 3.1 在 `Scripting/Managed/FixedStepSimulation.cs` 新增 `SingleStepRequestCount`（在 `RequestSingleStep()` 递增、`Reset()` 清零、`Advance()` 不递减）；新增 `Scripting/Managed/Scene/EntityBehaviorHost.cs` 并接入 `SceneRuntime.Tick` 与 `SceneRuntime.DetachTasks()`（同时覆盖编辑器试玩、场景切换、独立播放器与 `Host.Shutdown()`）：仅在活动游戏运行时驱动启用的实体脚本，支持 `OnStart` / `OnUpdate` / 同步暂停单步的 `OnFixedUpdate` / 逆序 `OnDestroy` 及单脚本异常隔离，零干扰 `JoltSceneWorld` 步进。
- [ ] 3.2 新增 `Scripting/Managed/Editor/ScriptInspector.cs` 与单脚本纯数据增量操作 `ScriptDeltaOp`（接入 `ED-07` `IUndoOperation` / `UndoHistory` 撤销栈，保持大场景 `O(1)` 与零 ALC 引用）并接入 `EditorSceneDocument`（位于「旋转 / 缩放」下方，不偏移既有像素测试），支持 `+ 添加脚本`、启用勾选、字段实时编辑、移除脚本、缺失脚本只读保活与试玩期只读展示；在 `AssetTypeCapabilities.cs` 新增内置 `builtin.entity-behavior` 创建模板并同步更新 `Test/GameInputTests/AssetCapabilitiesTests.cs` 与 `Tools/check_editor_launcher.py` 的内置创建器清单断言。

## 4. 单元、外部工程端到端、双配置与双门禁验收
- [ ] 4.1 在 `Test/GameInputTests/` 新增 `EntityBehaviorTests.cs` 并接入 `Program.cs`：覆盖发现与重复 ID 拒绝、`.scene` v5 往返与无脚本字节兼容、未知脚本保活、子场景脚本覆盖同步、`OnStart`/`OnUpdate`/`OnFixedUpdate`（含 Pause/Step）/`OnDestroy` 逆序执行、单脚本异常隔离、试玩隔离、Inspector 脚本编辑 + Undo/Redo，以及 `Retire()` 后可回收 ALC 清理。
- [ ] 4.2 在 `Tools/check_external_project.py` 扩展验证：外部工程挂载自定义 `EntityBehavior` 脚本后，分别在独立编辑器与导出的 `CascadedPlayer.exe` 中验证行为脚本真实执行。
- [ ] 4.3 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`，确认零编译错误且 `CA_BIND` 绑定指纹零新增变动，重编示例工程。
- [ ] 4.4 运行全量双门禁验收：`GameInputTests`、`CoreTests`（双配置）、`check_interface_encapsulation.py`（双配置 0 违规）、`check_assets.py`、`check_external_project.py`（双配置）、`check_editor_launcher.py`（双配置静默 + 双后端真桌面 `--interactive`）与 `check_standalone_player.py`。
- [ ] 4.5 记录 `evidence/verification.md`，同步 `docs/ROADMAP.md` 与 `docs/testing.md`，归档合并规范并独立提交。
