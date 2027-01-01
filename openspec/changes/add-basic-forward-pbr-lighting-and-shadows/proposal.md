# Proposal: Basic Forward PBR, Main Directional Lighting, Shadows & Texture Sampling (`RENDER-01`)

## Why

- 引擎现已打通 `ANIM-01`（glTF 2.0 PBR 材质槽元数据与贴图导入）、`ANIM-02`（静态/蒙皮网格双后端绘制）和 `PKG-02/03`（资产裁剪与可选包隔离），但 3D 渲染示例仍停留在纯色无阴影的简易着色，缺少可复用的标准 PBR 材质资产、贴图采样（BaseColor / Normal / MetallicRoughness）、主方向光光照与实时阴影通路。
- 当前阶段不追求复杂渲染管线（不做延迟渲染、不做多级联 CSM、不做 IBL/后处理栈），而是以**最小、清晰、双后端一致的前向渲染（Forward PBR）**快速补齐「基础 PBR + 主方向光光照与阴影 + 贴图采样」，使 3D 场景与骨骼角色开箱具备扎实的现代光照、材质与阴影质感。

## What Changes

1. **纯托管可选 3D 渲染包 `Packages/Rendering`（`Cascaded.Rendering.csproj`，0 C++ 绑定锁变更）**：
   - 新增独立可选包 `Packages/Rendering` 并登记到 `Tools/stage_engine_sdk.py`、`Tools/cascaded_project.py` 与 `sdk/msbuild/Cascaded.Game.targets`（与 `Packages/Math3D`/`Packages/Animation` 同级，2D 工程零载荷、`PKG-03` 可完整裁剪）。
   - **标准 PBR 材质资产与场景组件**（依托 `Cascaded.AssetGenerator` 自动生成编解码与 Inspector 编辑能力）：
     - `PbrMaterial`（`[AssetType("cascaded.rendering.pbr", Version = 1, Extension = ".mat")]` JSON `.mat`）：`BaseColorFactor`（RGBA）、`BaseColorTexture`（`AssetRef<Texture2D>`）、`NormalTexture`（`AssetRef<Texture2D>`）、`MetallicRoughnessTexture`（`AssetRef<Texture2D>`，沿用 glTF 通道约定 `G=Roughness, B=Metallic`）、`MetallicFactor`、`RoughnessFactor`、`AlphaCutoff`（`<=0` Opaque、`>0` AlphaTest）、`DoubleSided`、`CastShadows`、`ReceiveShadows`。严格遵守 `ASSET-06` 禁令：`.mat` 为用户 authoring 资产存放在 `CAAssets/`，永不写入 `AssetArtifacts.json`，且原生参与 `PKG-02 --prune-assets` 传递闭包裁剪（`.scene → .mat → .tex`）。
     - `DirectionalLight`（`[SceneComponent]` `cascaded.rendering.directional_light`）：`Color`、`Intensity`、`AmbientColor`、`AmbientIntensity`、`CastShadows`、`ShadowOrthoExtent`、`ShadowDepthBias`、`ShadowNormalBias`（光照方向取实体 `Transform.Rotation` 前向，场景无光源实体时提供默认日光回退）。
     - `PbrMaterialBinding`（`[SceneComponent]` `cascaded.rendering.pbr_material_binding`）：以 `AssetRef<PbrMaterial>` 为任意 `MeshRenderer` 或 `SkinnedMeshRenderer` 实体绑定材质，零反向耦合；工程通过 `IProjectSceneComponents` 注册生成的组件清单，并通过 `IProjectRendering.RegisterPipelines` 调用 `RegisterGraph` 接入渲染器。
2. **单图前向 PBR + 主方向光阴影管线（`ForwardPbrRenderer`）**：
   - **Pass 1（主方向光阴影深度 Pass，同 `frame.Graph` 内执行，额外同步提交 = 0）**：
     - 渲染单一正交主光源阴影贴图（默认 `2048×2048` `E_D32_SFLOAT`、`eDepthStencil | eSampled`），使用轻量 `ShadowDepth.slang` 绘制所有 `CastShadows=true` 的静态（及可选蒙皮）网格；
   - **Pass 2（前向 PBR 着色 Pass，同 `frame.Graph` 内执行）**：
     - 双后端 `ForwardPbr.slang`（含共享 PBR/阴影 `.hslang` 模块，可供蒙皮变体复用）：实现 Cook-Torrance GGX 镜面反射 + Lambert 漫反射 + BaseColor（sRGB→Linear）采样 + MetallicRoughness（G/B）采样 + 切线空间法线贴图采样（修正 glTF 缺失切线导入标记为 `w = 0`，切线缺失/退化或贴图缺失时安全回退顶点法线）+ 3×3 PCF 软阴影采样（含法线/深度偏移与视锥外恒亮保护）+ 简洁半球环境光与 ACES/Reinhard 色调映射 + sRGB 输出；
     - 自动管理内置 `1×1` 白图与 `1×1` 平坦法线图 `(128,128,255,255)` 兜底纹理，未绑贴图槽永不崩、永不采空句柄；GPU 贴图与 `ShaderStruct` 按资源缓存，稳态 `extraSubmits == 0`、`structAllocs == 0`。
3. **编辑器资产编辑与双后端像素真值回归**：
   - 现有 `AssetInspector` 原生支持 `.mat` 材质参数编辑与资产浏览器 `.tex` 拖放绑定、实时热刷新；`EditorSceneDocument` Inspector 原生编辑 `DirectionalLight` 与 `PbrMaterialBinding`；
   - 新增 `ForwardPbrTests`（接入 `GameInputTests`）与双后端 GPU 像素回归脚本 `Tools/check_forward_pbr.py`（验证真实贴图 UV 采样色块、金属 vs 粗糙高光对比、主光源遮挡投影区显著变暗、稳态 0 额外提交/0 `ShaderStruct` 分配、Vulkan/D3D12 双后端一致与 `PKG-02`/`PKG-03` 裁剪纯洁度）。

## Non-goals

- **不做**延迟渲染（Deferred G-Buffer）、多级联阴影（CSM）、点光源/聚光灯集群剔除（Clustered/Tiled）、IBL 环境贴图烘焙、SSAO/Bloom/TAA 后处理栈或材质节点图编辑器（保持简单、可控、易维护的前向 PBR 基线）。
- **不改** C++ 绑定/方法锁（`Tools/CodeGen/interface-ids.lock`、`binding-methods.lock` 保持 **0 变更**）。

## Capabilities

### New Capabilities
- `basic-forward-pbr-lighting-and-shadows`: 定义纯托管可选包 `Packages/Rendering` 的 `PbrMaterial`（`.mat`）、`DirectionalLight` / `PbrMaterialBinding` 组件、同图单光源阴影贴图 Pass + 前向 Cook-Torrance PBR 着色 + BaseColor/Normal/MetallicRoughness 贴图采样与兜底纹理契约，以及双后端像素真值验收标准。

### Modified Capabilities
- （无既有主规范破坏性变更：`ASSET-06` `.mat` 不入清单禁令、`PKG-02` 闭包裁剪与 `PKG-03` 2D 零载荷隔离保持 100% 不变。）

## Impact

- **Affected Components**: 新增 `Packages/Rendering/`（`Cascaded.Rendering.csproj`、`PbrMaterial.cs`、`LightingComponents.cs`、`ForwardPbrRenderer.cs`、`Resources/Shaders/{PbrCommon.hslang,ShadowDepth.slang,ForwardPbr.slang}`）、`Scripting/Managed/Assets/Importers/{GltfFormatParser.cs,ModelAssetCompiler.cs}`（缺失切线写 `w = 0` 无效标记）、`Tools/stage_engine_sdk.py`、`Tools/cascaded_project.py`、`sdk/msbuild/Cascaded.Game.targets`、`Test/GameInputTests/{GameInputTests.csproj,ForwardPbrTests.cs,Program.cs}`、`Tools/check_forward_pbr.py`。
- **Binding & ABI Impact**: **0 changes** to `Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock`。
- **Risk**: 中——需实测确认 `RenderPass.New(Array.Empty<ImageHandle>(), shadowDepth)` 纯深度 Pass 与 `E_D32_SFLOAT` (`eDepthStencil | eSampled`) 在 Vulkan 与 D3D12 双后端 Debug Validation Layer 均 0 报错且深度 NDC 范围 `[0, 1]` 严格一致。
