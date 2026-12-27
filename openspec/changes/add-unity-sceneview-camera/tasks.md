## 1. 维度无关视口导航输入与绑定扩展

- [ ] 1.1 [P] [US1] 核实 `IMGUIContext/header/IMGUIContext/IImGui.h`、`IMGUIContext/IMGUIContext.cpp`、`Tools/CodeGen/check_bindings.py` 与 `Scripting/Managed/ProjectRendering.cs` 现状，记录改前缺少飞行输入、Alt 轨道、帧时间与聚焦信号的红态基线。
- [ ] 1.2 [US1] 在 `imgui_display::SceneViewRect` 追加纯标量字段（`altOrbitX/Y`、`moveRight/Up/Forward`、`deltaSeconds`、`pointerX/Y`、`navFlags`），在 `IMGUIContext::DrawSceneView` 中按 `!io.WantTextInput` 与视口焦点/手势状态机采集输入，并同步更新 `Tools/CodeGen/check_bindings.py` 字段对拍。
- [ ] 1.3 [US1] 在 `Scripting/Managed/ProjectRendering.cs` 与 `ImGuiEditorShell.cs` 新增只读 `ViewportNavigation`（保留旧 `ViewportPointer` 兼容）与 `ViewportFrame.SelectedEntityId`（仅预览视口透传当前选中实体 UUID），确认空工程与纯 2D 工程零 3D 依赖。

## 2. Unity 风格自由 SceneView 相机实现

- [ ] 2.1 [US2] 基于 `3D-01` 已验证数学约定实现可复用的 Unity 风格 3D 自由相机控制器：右键自由视角（绕眼点旋转并同步焦点无跳变）+ `WASD/QE` 自由飞行 + `Shift/Ctrl` 变速 + 右键滚轮调速、`Alt+左键` 环绕、中键平移、非右键滚轮缩放、`F` 键聚焦选中物体（无选中回退全场景）。
- [ ] 2.2 [US2] 升级 `Samples/Mesh3D` 的 `EditorSceneCamera` / `SceneRenderer` 接入完整 `ViewportNavigation` 与 `SelectedEntityId`，并升级版本化 `SaveViewportState`/`RestoreViewportState`（保留 `flySpeed` 且兼容旧 32 字节快照）。

## 3. CPU 单测、双后端验证、文档同步与编译验证

- [ ] 3.1 [US1] [US2] 新增纯 CPU 单元测试覆盖全手势、眼点/焦点连续性、俯仰夹紧、滚轮调速、`F` 键聚焦、热重载往返与 `WantTextInput`/非悬停隔离负例；在 Vulkan 与 D3D12 双后端验证 SceneView 导航后像素变化、输入隔离及 `Tools/check_interface_encapsulation.py` / `Tools/run_gpu_regression.py` 全绿。
- [ ] 3.2 [US1] [US2] 同步更新 `openspec/specs/sceneview-free-camera/spec.md`、`docs/testing.md` 与 `docs/ROADMAP.md` 并留存轻量化验收证据。
- [ ] 3.3 [US1] [US2] 编译验证与修复：运行 `build.bat --offline-fetch --with-tracy --render-fixtures`，若失败则分析并修复直到 `BUILD SUCCESSFUL`。
