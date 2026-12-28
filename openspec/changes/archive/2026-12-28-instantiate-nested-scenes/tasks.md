## 1. 统一 `.scene` 实例关联模型与 `SceneCodec` v5（`Scripting.Managed.Scene`）

- [x] 1.1 [US1] 新增 `Scripting/Managed/Scene/SceneInstanceLink.cs` 并扩展 `Scene.cs` 与 `SceneCodec.cs`：
  - 定义 `SceneInstanceLink`（`SourceSceneGuid`、`SourceScenePath`、`InstanceId`、`SourceEntityId`、`Overrides`）并挂入 `Entity.SceneInstance`（支持 `Snapshot()` 深拷贝）；
  - `SceneCodec` 升级支持 v5 读写 `sceneInstance`（完整保持无 v5 字段时按 v1–v4 写出的向后兼容，拒绝 v1–v4 携带 v5 字段及非法 `sceneInstance` 结构）。

## 2. 子场景实例化、通用引用重映射、递归嵌套与覆盖同步（`SceneInstancing`）

- [x] 2.1 [US1] [US2] 新增 `Scripting/Managed/Scene/SceneInstancing.cs`：
  - 实现 `ExtractSubScene`（从选中实体及内部引用子树提取保存为独立 `.scene` 并保留内部引用关系）；
  - 实现 `Instantiate`（循环引用与最大深度检测、全新 `Entity.Id` 与共享 `InstanceId`、通用遍历组件 JSON 字符串字段自动重映射内部源实体 ID、顶层根实体默认标记 `transform.position` 为覆盖、支持嵌套子场景递归展开）；
  - 实现 `SyncScene`（依托 `3D-08` `AssetIdentityIndex` 按 `SourceSceneGuid` 优先 + `SourceScenePath` 回退递归同步未覆盖字段，保留实例 `Overrides`，源缺失或循环时完好保留现有实体并返回显式诊断）；
  - 实现 `MarkOverride`、`RevertOverride`、`RevertAllOverrides`、`ApplyToSourceScene`（按 `InstanceId` 反向重映射内部引用写回源 `.scene` 并同步同源实例）与 `UnpackInstance`。

## 3. 编辑器、协议镜像与资产浏览器集成

- [x] 3.1 [US2] 按三处镜像顺序更新 `Scripting/Managed/Editor/PROTOCOL.md`、`EditorWeb/src/protocol.ts` 与 `Scripting/Managed/Editor/EditorProtocol.cs`：为 `scene-asset-action` 纯加法新增 `instantiate-scene` 动作（不增新文件扩展名与新内置创建器）；在 `EditorWeb/src/assets.ts` 为 `.scene` 右键菜单与详情面板补齐「实例化到当前场景」入口（双击与「打开场景」保持不变）。
- [x] 3.2 [US2] 在 `Scripting/Managed/Editor/EditorSceneDocument.cs`、`ComponentInspector.cs` 与 `ImGuiEditorShell.cs` 接入：
  - 响应 `scene-asset-action: instantiate-scene`（校验防自嵌套、实例化并选中根实体、标脏文档）；
  - 打开场景时执行非破坏性 `SyncScene` 并在编辑子场景实例属性/Transform/组件/Gizmo 时自动登记 `Overrides`；
  - Inspector/Hierarchy 增加「保存为子场景 (.scene)」「同步源场景」「应用到源场景」「还原覆盖」「解包」入口及源路径/覆盖数/缺失或环路诊断显示，受 `Play.Busy` 严格保护且试玩副本零污染。

## 4. 单元测试、双门禁验收与全量构建

- [x] 4.1 [US1] [US2] 在 `Test/GameInputTests/` 新增 `SceneInstancingTests.cs` 并接入 `Program.cs`：覆盖多实体子场景多次实例化与内部引用重映射不串台、三层递归嵌套同步、直接自嵌套与间接成环显式拦截、修改源 `.scene` 同步未覆盖字段并保留实例覆盖、源 `.scene` 重命名与跨目录移动后持续同步、`ExtractSubScene`/`ApplyToSourceScene`/`RevertAllOverrides`/`UnpackInstance`、缺源优雅降级，以及 `SceneCodec` v1–v5 向后兼容。
- [x] 4.2 扩展 `Tools/check_editor_launcher.py --interactive`：在双后端真桌面门禁下验证子 `.scene` 创建、通过 `scene-asset-action: instantiate-scene` 实例化进场景、覆盖/同步与清理零污染，运行全量双配置构建（`RelWithDebInfo --render-fixtures`、`Debug --render-fixtures`、`Samples/PhysicsSandbox3D/build.py`）、`CoreTests`、`GameInputTests`、`Tools/test_check_assets.py`、`check_interface_encapsulation.py`、`run_gpu_regression.py`、12/12 `GPUBackendTester --headless 1`、双配置静默门禁及双后端真桌面 `--interactive` 门禁并目检高清截图，在 `evidence/verification.md` 记录完整实测证据。
