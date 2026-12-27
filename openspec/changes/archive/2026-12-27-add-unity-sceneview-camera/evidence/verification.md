# `add-unity-sceneview-camera`（3D-01b）验收记录

## 交付内容

1. **维度无关视口导航契约（C++ & C# 宿主）**
   - `IMGUIContext/header/IMGUIContext/IImGui.h`：`imgui_display::SceneViewRect` 追加纯标量字段 `altOrbitX`, `altOrbitY`, `moveRight`, `moveUp`, `moveForward`, `deltaSeconds`, `pointerX`, `pointerY`, `navFlags` 与 `kSceneViewNav*` 常量，保持既有字段零改动。
   - `IMGUIContext/IMGUIContext.cpp`：实现手势与焦点隔离状态机（`RMB` 自由漫游、`Alt+LMB` 环绕、`MMB` 平移、普通左键单击脉冲与 >4px 拖拽互斥、`WASD/QE` + `Shift`/`Ctrl` 严格门控于 `rightActive && !io.WantTextInput`、`F` 聚焦严格门控于 `(hovered || focused) && !io.WantTextInput`）。
   - `Tools/CodeGen/check_bindings.py`：同步校验扩展后的 `SceneViewRect` 共享值类型字段对拍（0 项问题）。
   - `Scripting/Managed/ProjectRendering.cs` & `Scripting/Managed/Editor/ImGuiEditorShell.cs`：新增只读 `ViewportNavFlags`、`ViewportNavigation`、`ViewportFrame.Navigation`、`ViewportFrame.SelectedEntityId`（仅预览视口在非试玩态透传选中实体 UUID），保留既有 `ViewportPointer` 100% 兼容且宿主零 3D 依赖。

2. **Unity 风格自由 3D 相机控制器（`Packages/Math3D` + `Samples/Mesh3D`）**
   - `Packages/Math3D/SceneViewCamera3D.cs`：实现 `Bounds3D`、`CameraNavigationInput`、`SceneViewCamera3D`（右键自由视角绕眼点旋转并同步焦点 `Center = Eye + Forward * Distance`、`WASD/QE` 局部右/前与世界 Y 轴飞行、对角归一化、`Shift=3x`/`Ctrl=0.25x`、右键滚轮调速、`Alt+LMB` 绕焦点环绕、`MMB` 视图平面平移、非右键滚轮缩放、`F` 键聚焦保留当前朝向、40 字节 `CAM2` 版本化状态存取且兼容旧 32 字节快照）。
   - `Samples/Mesh3D/CAResources/Game/EditorSceneCamera.cs` & `SceneRenderer.cs`：接入 `SceneViewCamera3D`、`ViewportFrame.Navigation` 与 `SelectedEntityId` 聚焦。

## 验证结果

- **纯 CPU 单测（`Test/Math3DTests`）**：`dotnet run --project Test\Math3DTests\Math3DTests.csproj` 全部通过（`sceneview_free_camera=PASS`，覆盖全手势、眼点/焦点连续性、俯仰夹紧、滚轮调速、`F` 聚焦、40B/32B 热重载往返）；`--negative` 反例通过（`negative_wrong_order_detected=PASS`）。
- **双后端编辑器端到端验收（`TestEditorAgentControl`）**：
  - `GPUBackendTester.exe --backend vulkan --headless 2 --test TestEditorAgentControl` → **PASS**（退出码 0）
  - `GPUBackendTester.exe --backend d3d12 --headless 2 --test TestEditorAgentControl` → **PASS**（退出码 0）
  - 实测覆盖：`F` 键聚焦选中实体（网格像素恢复可见）、`RMB+W` 自由飞行（预览像素变化）、`Alt+LMB` 绕焦点环绕（预览像素变化）、`MMB` 平移、滚轮缩放、失焦取消/重激活、搜索框文本焦点下 `W` 键零泄漏、游戏与场景文档零污染。
- **双后端专项与静默回归**：
  - `TestImGuiDockingSceneView`（Vulkan / D3D12）：**PASS**
  - `TestProjectRenderPipelines`（Vulkan / D3D12）：**PASS**
  - `python Tools\run_gpu_regression.py --exe out\build\x64-relWithDebugInfo\bin\GPUBackendTester.exe`：`quiet/vulkan: pass (16 tests)`、`quiet/d3d12: pass (16 tests)`，0 可见窗 / 0 前台激活。
- **工程独立性与零 3D 依赖**：
  - `dotnet build Samples\Mesh3D\Scripting\Game\Cascaded.Game.csproj -p:MeshEcs=true`：**0 错误**
  - `Samples/Empty` 构建输出不含 `Cascaded.Math3D.dll`（`EMPTY_NO_MATH3D=PASS`）。
- **双配置构建、核心单测与接口封装门禁**：
  - RelWithDebInfo（`.\build.bat --no-configure --offline-fetch --with-tracy --render-fixtures`）：**BUILD SUCCESSFUL**，`check_bindings.py` 0/0/0，`CoreTests.exe` **PASS**，`check_interface_encapsulation.py` **0 violations**。
  - Debug（`python build.py --config Debug --no-configure --offline-fetch --with-tracy`）：**BUILD SUCCESSFUL**，`check_bindings.py` 0/0/0，`CoreTests.exe` **PASS**，`check_interface_encapsulation.py` **0 violations**。
