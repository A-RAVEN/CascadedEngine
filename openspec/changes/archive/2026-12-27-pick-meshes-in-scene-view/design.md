## Context

`3D-01b` 已在 `SceneViewRect` 与 `ViewportFrame.Navigation` 中提供视口局部像素坐标（`pointerX`/`pointerY`）与普通左键单击标志位（`LeftClicked`，天然与 `Alt+左键` 环绕、右键自由漫游互斥）；`3D-05` 已提供所有网格实体的世界矩阵。当前编辑器只能通过左侧 Hierarchy 列表修改 `EditorSceneDocument.Selection`，需要补齐 SceneView 直接点选网格到 Inspector 联动的最后一环。

## Goals / Non-Goals

**Goals:**
- 在 `ViewportFrame` 上新增维度无关的受控选中请求入口（`RequestSelection(string entityId)`），仅对 `ViewportPurpose.Preview` 生效且遵循编辑器试玩/待切换守卫，保持接口封装不暴露 `EditorSceneDocument`。
- 在可选 3D C# 代码中实现基于 `3D-01` 相机与 `3D-05` 世界变换的纯 CPU 视口射线生成与网格拾取（AABB 粗筛 + Möller–Trumbore 三角形相交），返回最近可见命中。
- 在 `Samples/Mesh3D` 中接入左键点击选物与点空清空，与 `3D-01b` 的 `F` 键聚焦、`Alt+左键` 环绕形成完整视口编辑闭环。

**Non-Goals:**
- 不实现框选、多选（Shift/Ctrl 加选）或 GPU Pick Buffer。
- 不实现 Gizmo 轴拖拽或句柄拦截（归 `3D-07`）。
- 不把射线或三角形相交代码放入 `Scripting.Managed` 核心。

## Decisions

1. **维度无关的选中回调契约（`ProjectRendering.cs` & `ImGuiEditorShell.cs`）**：
   - `ViewportFrame` 新增 `public void RequestSelection(string entityId)`（`null`/空串表示清空选中）：
     - 校验 `Live`（回调返回后调用抛 `InvalidOperationException`，与 `Graph`/`Color` 借用规则一致）；
     - 仅在 `Purpose == ViewportPurpose.Preview` 且存在宿主委托时记录当帧选中意图（同一帧内后一次调用覆盖前一次）；
     - 宿主在 `RenderDocument` 返回后，仅当 `!Document.Play.Busy && !Document.Pending` 时应用到 `EditorSceneDocument.Select(entityId)`，并联动取消资产面板选中态（与 Hierarchy 点击行为一致），刷新 Inspector 展示。
2. **统一的视口像素到世界射线反投影（遵循 `3D-01`）**：
   - 给定 `pointerX ∈ [0, width]`、`pointerY ∈ [0, height]`（屏幕左上原点，Y 向下）：
     - NDC 映射：`ndcX = 2f * (pointerX / width) - 1f`、`ndcY = 1f - 2f * (pointerY / height)`；
     - 用 `Matrix4x4.Invert(viewProjection)` 反投影近平面点 `(ndcX, ndcY, 0, 1)` 与远平面点 `(ndcX, ndcY, 1, 1)`，做齐次除法后构造单位化射线 `(origin, direction)`；
     - 验证射线方向在 Vulkan 与 D3D12 双后端渲染画面的上下方向与真实绘制像素严格吻合（不存在 Y 翻转错位）。
3. **两阶段精确相交（AABB 粗筛 + 局部空间三角形相交）**：
   - 对每个含有效网格的实体，先用其世界 AABB 做 Slab 相交测试快速剔除；
   - 对穿过 AABB 的实体，将世界射线或三角形统一到同一空间（优先使用 `Inverse(worldMatrix)` 将射线转至局部空间做 Möller–Trumbore，并在世界空间用 `t_world = Vector3.Distance(origin, hitWorld)` 比较真实最近距离，避免非均匀缩放扭曲 `t` 排序；退化不可逆矩阵则回退变换三角形顶点到世界空间测试）；
   - 仅接受相机前向可见区间（近裁剪面之后、`t > 0`），按最近世界距离选取赢家，平局按确定性场景顺序决出。
4. **与相机手势零冲突**：
   - 仅当 `frame.Navigation.LeftClicked` 为真（已在 C++ 侧排除 `Alt+左键` 环绕、右键按住漫游、拖拽位移超阈值与 `WantTextInput`）时触发拾取。

## Risks / Trade-offs

- **屏幕 Y 方向或投影矩阵转置误判导致点击上下颠倒** → 在 CPU 单测与双后端离屏像素对照中，用上下非对称摆放的两物体分别验证命中点坐标与实际像素位置一致。
- **高面数网格逐帧 CPU 遍历开销** → 仅在 `LeftClicked` 当帧触发一次拾取（平时零开销），且缓存网格局部 AABB 做前置粗筛。
- **试玩期间误改编辑文档选中状态** → 宿主侧在 `Document.Play.Busy` 或 `Pending` 时忽略 `RequestSelection`，确保试玩隔离。
