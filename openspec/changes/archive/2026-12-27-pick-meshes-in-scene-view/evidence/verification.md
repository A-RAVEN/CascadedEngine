# `pick-meshes-in-scene-view`（3D-06）验收记录

## 交付内容

1. **维度无关的视口选中回调契约（`Scripting/Managed`）**
   - `Scripting/Managed/ProjectRendering.cs`：新增 `ViewportFrame.RequestSelection(string entityId)`（带 `Live` 生命周期校验，回调外调用抛 `InvalidOperationException`；仅 `ViewportPurpose.Preview` 记录选中意图，`Game` 视口静默忽略），并在 `RenderViewport.Draw` 成功后回调宿主委托。
   - `Scripting/Managed/Editor/EditorSceneDocument.cs` & `ImGuiEditorShell.cs`：新增 `SelectFromPreview(string entityId, Action onSelected)`（在 `Play.Busy` 或 `pending` 切换确认态时拒绝改写；合法实体选中时同步 `AssetsPanel.Deselect()` 驱动 Inspector 与 Hierarchy 联动；空/null 清空选中）。

2. **纯 CPU 3D 射线生成与两阶段网格拾取（`Packages/Math3D` + `Samples/Mesh3D`）**
   - `Packages/Math3D/RayPicking3D.cs`：实现 `Ray3D`、`RayHit3D`、`PickableMesh3D`、`TryCreateViewportRay`（屏幕左上原点 Y 向下反投影 NDC `[0, 1]` 裁剪区间）、`IntersectsBounds`（世界 AABB Slab 粗筛）、`IntersectsTriangle`（双面 Möller–Trumbore）、`TryPickMesh`（局部射线相交 + 真实世界距离排序防止非均匀缩放扭曲，退化不可逆矩阵自动回退世界空间三角形相交）与 `PickNearest`。
   - `Samples/Mesh3D/CAResources/Game/SceneRenderer.cs`：缓存网格局部包围盒，在 `ViewportPurpose.Preview && frame.Navigation.LeftClicked` 时基于当帧 `viewProjection` 与 `3D-05` 世界矩阵执行射线拾取并调用 `frame.RequestSelection`，与 `Alt+LMB` 环绕、右键漫游、>4px 拖拽互斥且无缝衔接 `F` 聚焦。

## 验证结果

- **纯 CPU 单测（`Test/Math3DTests`）**：`dotnet run --project Test\Math3DTests\Math3DTests.csproj` 全部通过（`ray_picking_3d=PASS`），覆盖前后遮挡、父子层级与非均匀缩放下世界距离排序、上下非对称像素 Y 向下无翻转、零 Z 缩放退化网格回退、相机背后/近裁剪面之前剔除、点空未命中与越界像素拒绝。
- **生命周期与视口隔离单测（`Test/GameInputTests`）**：`dotnet run --project Test\GameInputTests\GameInputTests.csproj` **PASS**，验证 `ViewportFrame.RequestSelection` 正常记录/清空、回调外调用抛 `InvalidOperationException` 及 `ViewportPurpose.Game` 忽略选中请求。
- **双后端编辑器端到端验收（`TestEditorAgentControl`）**：
  - `GPUBackendTester.exe --backend vulkan --headless 2 --test TestEditorAgentControl` → **PASS**
  - `GPUBackendTester.exe --backend d3d12 --headless 2 --test TestEditorAgentControl` → **PASS**
  - 实测覆盖：`F` 聚焦选中网格后点击左上角空白清空选中（`scene_selection == "-"`）、点击居中网格精确拾取回 `firstEntity` 并同步 Inspector、普通左键拖拽（28px）与 `Alt+LMB` 环绕均不改变选中态。
- **双后端网格与静默回归**：
  - `TestReferencedSceneMeshes`（Vulkan / D3D12）：**PASS**
  - `python Tools\run_gpu_regression.py --exe out\build\x64-relWithDebugInfo\bin\GPUBackendTester.exe`：`quiet/vulkan: pass (16 tests)`、`quiet/d3d12: pass (16 tests)`。
- **工程独立性、双配置构建、核心单测与接口封装门禁**：
  - `Samples/Mesh3D`（`MeshEcs=true`）：**0 错误**；`Samples/Empty`：`EMPTY_NO_MATH3D=PASS`。
  - RelWithDebInfo（`.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures`）与 Debug（`python build.py --config Debug --no-configure --offline-fetch --with-tracy`）：均 **BUILD SUCCESSFUL**，`CoreTests.exe` **PASS**，`check_interface_encapsulation.py` **0 violations**。
