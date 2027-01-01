# skinned-forward-pbr-and-editor-preview Specification

## Purpose
定义纯托管可选包 `Packages/Rendering` 的零耦合蒙皮前向 PBR + 主方向光动态阴影扩展（`ForwardPbrSkinnedDraw` / `CollectSkinnedDraws` / `ForwardPbrSkinned.slang` / `ShadowDepthSkinned.slang`），以及编辑器单实例 `ICefPanel` 内嵌面板模式切换（`assets.html ↔ anim-graph.html`）与零外部浏览器弹窗契约（`RENDER-02`，2027-01-01 归档）。

## Requirements

### Requirement: 零耦合纯数据蒙皮前向 PBR 与主方向光动态阴影渲染
`Packages/Rendering` SHALL 在不静态引用 `Packages/Animation` 的前提下，扩展 `ForwardPbrRenderer` 支持在同一 `frame.Graph` 内将蒙皮网格与静态网格统一纳入主方向光阴影与前向 Cook-Torrance PBR 渲染：
- 公开纯数据提交结构 `ForwardPbrSkinnedDraw` 与零稳态分配收集回调 `CollectSkinnedDraws`，消费 `Scripting.Managed.Assets.Mesh` 既有 24B `SkinStream`（双 `eR32_UInt` 打包 4×`ushort` 关节索引 + `float4` 权重），支持磁盘 `MeshKey` 解析与内存 `Mesh` 实例提交；
- 当提交的蒙皮矩阵为空时，渲染器 MUST 自动回退至安全单位矩阵切片，不得越界采样或崩溃；
- Pass 1 阴影深度（`ShadowDepthSkinned.slang`）与 Pass 2 前向 PBR（`ForwardPbrSkinned.slang`）MUST 与静态路径共享 `PbrCommon.hslang` 光照与 3×3 PCF 阴影计算，支持 `BaseColorTexture`、`NormalTexture`、`MetallicRoughnessTexture`、`AlphaCutoff` 镂空阴影、`DoubleSided` 背面法线翻转、`CastShadows` 与 `ReceiveShadows`；
- 蒙皮矩阵与对象数据缓冲 MUST 采用按需 2× 几何扩容与帧延迟回收机制并经 `frame.Graph.ScheduleData` 同图上传，稳态帧 MUST 保持 `LastExtraUploadSubmissions == 0` 与 `LastShaderStructAllocations == 0`；缓冲扩容重建后 MUST 自动更新已缓存材质的绑定句柄，Vulkan 与 D3D12 双后端像素结果一致且 Debug 验证层零错误。

#### Scenario: 蒙皮角色驱动骨骼动作产生真实 PBR 着色与地面动态阴影位移
- **WHEN** 在 `ForwardPbrRenderer` 中同时提交静态 PBR 接收地面、主方向光（`CastShadows = true`）与带 `PbrMaterial` 的蒙皮角色，并分别以绑定姿态（帧 A）和骨骼旋转姿态（帧 B）在 Vulkan 与 D3D12 渲染
- **THEN** 帧 B 相对帧 A 的角色 PBR 着色像素与地面阴影区域 MUST 均发生真实位移；Vulkan 与 D3D12 同姿态输出像素 MUST 一致；稳态 `LastExtraUploadSubmissions` 与 `LastShaderStructAllocations` MUST 为 `0`，且 Debug 验证层零报错

#### Scenario: 蒙皮矩阵 2× 动态扩容与空矩阵安全回退
- **WHEN** 某帧先提交空 `CpuSkinMatrices` 的蒙皮网格，随后连续增加关节矩阵数量超过初始容量（256）触发缓冲 2× 扩容
- **THEN** 空矩阵绘制 MUST 安全渲染为绑定姿态无 NaN/崩溃；扩容后 `SkinMatrixBufferCapacity` MUST 按 2× 增长，后续帧重绑新缓冲句柄渲染正常，旧缓冲延后安全回收无悬空访问，且 `Cascaded.Rendering.dll` 元数据中对 `Cascaded.Animation` 的引用数 MUST 为 `0`

### Requirement: 编辑器内置面板模式切换与零外部浏览器弹窗
编辑器 MUST 通过既有单实例 `ICefPanel`（`CefPanelHost`）提供内置页面模式切换（`AssetBrowser` ↔ `AnimGraph`），彻底禁止以系统外部浏览器启动 `anim-graph.html`：
- `Scripting/Managed/Editor/` 内 MUST 不存在打开 `anim-graph.html` 的 `Process.Start(UseShellExecute = true)` 外部浏览器调用；
- `CefPanelHost` 作为面板模式单一真相源，在未设置 `CASCADED_CEF_PANEL_URL` 覆写时按模式通过 `ICefPanel::Navigate` 在 `/assets.html` 与 `/anim-graph.html` 间切换，并向读数输出 `cef_mode`；切换至 `AnimGraph` 时停用资产树 DOM 轮询避免误报，切回 `AssetBrowser` 后既有资产浏览器功能与 DOM 契约完全保持；
- 编辑器 MUST 在「动画监视器」面板、顶部「视图」菜单、`EditorWeb/src/anim-graph.ts` 顶栏返回按钮及 `CommandBus` `editor.panel.mode` 命令提供一致的模式切换入口；
- `EditorService` 在 `/anim-graph.html` 静态产物缺失时 MUST 返回显式 `503` 中文诊断页并记录去重日志（与 `/assets.html`、`/spike.html` 一致）。

#### Scenario: 编辑器内嵌切换动画拓扑图并切回资产浏览器
- **WHEN** 在编辑器中通过「动画监视器」或 `editor.panel.mode` 切换至 `anim-graph`，再切换回 `assets`
- **THEN** `CefPanelHost` MUST 经 `ICefPanel::Navigate` 加载 `/anim-graph.html`（`cef_mode=anim-graph`）并在停靠面板内渲染，全过程 MUST 不启动任何外部浏览器进程；切回 `assets` 后 `cef_mode=assets` 且资产浏览器树正常可用；若删除 `anim-graph.html` 后访问 `/anim-graph.html`，`EditorService` MUST 返回 HTTP `503` 诊断页
