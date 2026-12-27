# `add-transform-3d-relations`（3D-05）验收记录

## 交付内容

1. **通用场景组件 `String` 字段支持（维度无关）**
   - `Scripting/Managed/Scene/SceneComponents.cs`：新增 `FieldKind.String` 与 `FieldFormats.String`。
   - `Scripting/AssetGenerator/ComponentGenerator.cs`：支持在 `[SceneComponent]` 结构体中生成 `string` 字段编解码器。
   - `Scripting/Managed/Editor/ComponentInspector.cs`：支持在 Inspector 中通过 `InputTextOnEnter` 编辑 `FieldKind.String`。

2. **可选 3D 层级变换求解器与父引用组件**
   - `Packages/Math3D/TransformHierarchy3D.cs`：实现零外部依赖的迭代式 `O(N)` 求解器 `TransformHierarchy3D.Solve`（行向量 `World(child) = Local(child) * World(parent)`、无递归栈溢出风险）、`TryExtractWorldPose`、`TryDecomposeTransform` 与 `TryReparent`（环/自引用/缺失父引用/退化非可逆父矩阵显式拒绝且零 NaN）。
   - `Samples/Mesh3D/CAResources/Game/TransformParent.cs`：定义 `[SceneComponent("transform.parent")] public struct TransformParent { public string ParentId; }` 及 `SceneTransformHierarchy` 适配助手。
   - `Samples/Mesh3D/CAResources/Game/{MeshProject,SceneView,EditorSceneCamera,SceneRenderer,Ecs/MeshViews}.cs` 与 `Samples/Mesh3D/Scripting/Game/Cascaded.Game.csproj`：全路径（普通绘制、`MeshEcs`、`EditorSceneCamera` 世界包围盒及相机刚体父跟随）接入每帧一次求解的世界矩阵，同时保持历史无父组件场景与 `Samples/Empty` 零 3D 依赖。

## 验证结果

- **纯 CPU 单测（`Test/Math3DTests`）**：`dotnet run --project Test\Math3DTests\Math3DTests.csproj` 全部通过（`transform_hierarchy_3d=PASS`），覆盖三级嵌套+非均匀缩放+逆序输入、`Reparent(keepWorldPose: true/false)` 与脱离根节点、自引用、2/3 节点环+拖尾+健康兄弟节点、缺失父引用、零缩放不可逆父矩阵拒绝无 NaN、非有限输入降级与 1000 层深链无栈溢出。
- **组件持久化单测（`Test/GameInputTests`）**：`dotnet run --project Test\GameInputTests\GameInputTests.csproj` **PASS**。
- **双后端 GPU 端到端验收（`TestReferencedSceneMeshes`）**：
  - `GPUBackendTester.exe --backend vulkan --headless 2 --test TestReferencedSceneMeshes` → **PASS**
  - `GPUBackendTester.exe --backend d3d12 --headless 2 --test TestReferencedSceneMeshes` → **PASS**
  - 覆盖：历史 v1–v3 场景零回归；v4 父子场景保存重开验证（`hierarchy`，子网格位于左半区）；修改父节点位置同步带动子网格移至右半区（`hierarchyMoveParent`）；重开资产验证试玩隔离恢复左半区（`hierarchyRestore`）；2 节点环 + 缺失父引用并存场景输出含 `cycle` 与 `missing-parent-id` 诊断且健康绿网格正常绘制（`hierarchyCycle`）。
- **双后端编辑器与静默回归**：
  - `TestEditorAgentControl`（Vulkan / D3D12）：**PASS**
  - `python Tools\run_gpu_regression.py --exe out\build\x64-relWithDebugInfo\bin\GPUBackendTester.exe`：`quiet/vulkan: pass (16 tests)`、`quiet/d3d12: pass (16 tests)`。
- **工程构建、核心单测与接口封装门禁**：
  - `Samples/Mesh3D`（`MeshEcs=true`）：**0 错误**；`Samples/Empty`：`EMPTY_NO_MATH3D=PASS`。
  - RelWithDebInfo（`.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures`）与 Debug（`python build.py --config Debug --no-configure --offline-fetch --with-tracy`）：均 **BUILD SUCCESSFUL**，`CoreTests.exe` **PASS**，`check_interface_encapsulation.py` **0 violations**。
