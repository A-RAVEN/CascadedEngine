# Design: Basic Forward PBR, Main Directional Lighting, Shadows & Texture Sampling (`RENDER-01`)

## Context

- 引擎底层已具备双后端（Vulkan 1.2 & D3D12）`GPUGraph`、Slang 着色器编译链、`CAMH v2`（分离 `PositionStream` + `AttributeStream(Normal/UV/Tangent)` + `MaterialSlots`）、`CATX`（`Texture2D`）与 `Cascaded.AssetGenerator` 强类型资产/组件生成。
- 实测核对显示：
  - `GraphRecord.Bindings.cs` 已提供 `RenderPass.New(ImageHandle[] colors, ImageHandle depth)` + `.SetDepthAttachmentConfig(AttachmentConfig.ClearDepthStencil())`；
  - `D3D12RenderBackend/private/ResourceManagment/MemoryManager.cpp:602` 已将 `DXGI_FORMAT_R32_TYPELESS` 映射为 `D32_FLOAT` DSV 与 `R32_FLOAT` SRV，`VulkanTexture.cpp:44` 与 `VulkanGraphExecutor.cpp:1723` 已支持 `E_D32_SFLOAT` 与 `vk::ImageAspectFlagBits::eDepth`。
- 本设计恪守简洁原则：只做 **前向渲染 + 单个主方向光 + 单张 2048×2048 正交阴影图（3×3 PCF）+ 三张核心贴图（BaseColor / Normal / MetallicRoughness）**，零 C++ `CA_BIND()` 绑定锁改动。

## Goals / Non-Goals

- **Goals**:
  - 独立可选包 `Packages/Rendering`（`Cascaded.Rendering.dll`），2D/无 PBR 工程零载荷；
  - 同 `frame.Graph` 内串接「Shadow Depth Pass → Forward PBR Color Pass」，额外 GPU 同步提交 = `0`，稳态 `ShaderStruct` 分配 = `0`；
  - Vulkan & D3D12 双后端画面与阴影像素对齐、Debug Validation Layer 0 报错；
  - 完整兼容 `AssetRef<Texture2D>` / `AssetRef<PbrMaterial>` 双写引用、`AssetInspector` 实时编辑与 `PKG-02` 导出裁剪。
- **Non-Goals**:
  - 不做 CSM 多级联、点/聚光阴影、延迟渲染、IBL、后处理栈或材质节点图。

## Architecture Decisions

### D1: 资产与组件契约（`Packages/Rendering`）
- **`PbrMaterial`**（`[AssetType("cascaded.rendering.pbr", Version = 1, Extension = ".mat")]`、`[CreateAssetMenu("Rendering/PBR Material")]`，扩展名 `.mat`）：
  - `Vector4 BaseColorFactor = Vector4.One`
  - `float MetallicFactor = 0.0f`（钳位 `[0, 1]`）
  - `float RoughnessFactor = 0.5f`（钳位 `[0.04, 1]` 防 GGX 除零）
  - `float AlphaCutoff = 0.0f`（`<= 0` Opaque、`> 0` 在片元中 `if (albedo.a < alphaCutoff) discard;`）
  - `bool DoubleSided = false`
  - `bool CastShadows = true`、`bool ReceiveShadows = true`
  - `AssetRef<Texture2D> BaseColorTexture`、`AssetRef<Texture2D> NormalTexture`、`AssetRef<Texture2D> MetallicRoughnessTexture`
- **`DirectionalLight`**（`[SceneComponent("cascaded.rendering.directional_light", Version = 1)]`）：
  - `Vector3 Color = Vector3.One`、`float Intensity = 3.0f`
  - `Vector3 AmbientColor = new(0.18f, 0.22f, 0.28f)`、`float AmbientIntensity = 1.0f`
  - `bool CastShadows = true`、`float ShadowOrthoExtent = 15.0f`、`float ShadowDepthBias = 0.0015f`、`float ShadowNormalBias = 0.02f`
  - 主光方向由所在实体的 `Transform.Rotation` 变换前向 `(0, 0, -1)` 得出（归一化）；场景内无该组件时使用默认斜上方日光 `Normalize(-0.5, -1.0, -0.4)`。
- **`PbrMaterialBinding`**（`[SceneComponent("cascaded.rendering.pbr_material_binding", Version = 1)]`）：
  - `AssetRef<PbrMaterial> Material`
  - 保持与 `MeshRenderer`、`SkinnedMeshRenderer` 完全正交，不修改 `Scripting.Managed` 核心场景契约，且 `export_standalone.py --prune-assets` 自动沿 JSON `AssetRef` 追踪 `.scene → .mat → .tex`；
  - 工程侧沿用 `Packages/Animation` 约定：通过 `IProjectSceneComponents` 注册 `Packages/Rendering` 生成的组件清单，通过 `IProjectRendering.RegisterPipelines` 调用 `RegisterGraph` 接入 `ForwardPbrRenderer`，`Test/GameInputTests/GameInputTests.csproj` 添加 `Packages/Rendering/Cascaded.Rendering.csproj` 项目引用。

### D2: 同图两 Pass 前向阴影架构（0 额外同步提交）
- **Pass 1（`ShadowDepth`）**：
  - 在 `frame.Graph` 申请或复用 `2048×2048` `E_D32_SFLOAT` 深度图（若 `CastShadows=true` 且有投射物）：
    - 正交视图投影矩阵 `lightVP` 以相机前方聚焦点（或场景包围盒中心）为中心、半宽 `ShadowOrthoExtent`、近远裁面 `[-ShadowOrthoExtent*2, ShadowOrthoExtent*2]`，采用与 `CameraProjection3D` 一致的 `[0, 1]` 深度 NDC 约定，并对光照空间像素中心做 Texel Snapping 减轻阴影锯齿抖动；
    - 优先通过 `RenderPass.New(Array.Empty<ImageHandle>(), shadowDepth).SetDepthAttachmentConfig(AttachmentConfig.ClearDepthStencil())` 执行纯深度 Pass（若双后端测试发现任一后端在 0 color attachment 路径存在底层缺陷，允许在对应后端修复或采用最小单通道 `E_R32_SFLOAT` 线性深度备选，但必须在双后端 Debug Validation Layer 0 报错下实测确认，绝不静默降级阴影）；
    - 阴影 PSO 必须显式开启深度测试、深度写入并将比较函数设为 `eLess`（不可依赖 `NativeRenderSugar.cs` 的默认 `depthTest=false / depthWrite=false / eGEqual`），且保留片元着色器入口以满足双后端现有图形管线校验；
    - `ShadowDepth.slang` 对 Opaque 投射物走纯 `PositionStream`（12B）+ `ObjectModel` 快速路径（复用 `ANIM-01` `CAMH v2` 独立位置流）；对 AlphaTest 投射物（`AlphaCutoff > 0`）额外消费 UV 属性流与 `BaseColorTexture`，执行与前向 Pass 一致的 `if (albedo.a < alphaCutoff) discard;` 片元裁剪，避免镂空材质投影成实心矩形。
- **Pass 2（`ForwardPbr`）**：
  - 采样 Pass 1 产出的 `shadowDepth`（`GPUTextureView` `ETextureAspect.eDepth`，`LinearClamp` 或 `PointClamp` + 3×3 手写 PCF 滤波）与各材质的三张贴图；
  - 复用 `frame.Graph` 一次 `ScheduleData` 合并上传全局 `SceneLightUniform`（相机矩阵、相机位置、主光方向/色/强度、环境光、`lightVP`、阴影偏置与纹理尺寸）与逐实例 `ObjectUniform`（`Model`、`NormalMatrix`、`MaterialParams`）。

### D3: 简洁标准的 Cook-Torrance PBR 着色与贴图兜底（`PbrCommon.hslang` + `ForwardPbr.slang`）
- **着色方程（精简无花哨）**：
  - BaseColor：`albedo = pow(baseTex.rgb, 2.2) * baseColorFactor.rgb`，`alpha = baseTex.a * baseColorFactor.a`；
  - Metallic/Roughness：`mrTex = metallicRoughnessTex.Sample(...)`，`metallic = saturate(mrTex.b * metallicFactor)`，`roughness = clamp(mrTex.g * roughnessFactor, 0.04, 1.0)`；
  - Normal：同步将 `GltfFormatParser.cs` 与 `ModelAssetCompiler.cs` 中 glTF 缺失 `TANGENT` 时的占位值由 `(1,0,0,1)` 改为无效标记 `(1,0,0,0)`（保留既有 `CAMH` 布局与真实有效切线）；着色端当 `abs(tangent.w) > 0.5` 且切线长度非退化且绑定法线贴图时，按 Gram-Schmidt 构建 `TBN` 解包 `nTS = normalTex.xyz * 2 - 1`，否则安全回退归一化顶点法线；
  - BRDF：GGX 法线分布 $D$ + Smith-Schlick 几何项 $G$ + Schlick 菲涅尔 $F$（$F_0 = \text{lerp}(0.04, \text{albedo}, \text{metallic})$），能量守恒漫反射 $k_D = (1 - F)(1 - \text{metallic})$；
  - Shadow：将世界坐标沿世界法线偏移 `shadowNormalBias` 后投影至 `lightVP` 得 `(u, v, z)`，若超出 `[0,1]` 则 `shadow = 1.0`；否则 3×3 邻域比较 `z - shadowDepthBias <= sampleDepth` 求平均遮挡率；
  - 环境光与色调映射：`color = ambient * albedo * (1 - metallic * 0.5) + directRadiance * shadow`，经 ACES Filmic 映射后 `pow(color, 1/2.2)` 输出。
- **贴图资源缓存与默认兜底**：
  - 渲染器初始化时懒上传 2 张 `1×1` 静态 `GPUTexture`（`White1x1 = (255,255,255,255)`、`FlatNormal1x1 = (128,128,255,255)`）和 1 张 `1×1` 可上传颜色格式 **`E_R32_SFLOAT`**（值 `1.0f`，普通采样视图 `ETextureAspect.eColor`）兜底阴影图——因为 `VulkanGraphExecutor` 禁止通过 `ScheduleData` 上传深度格式纹理；当主光 `CastShadows=false` 或场景无任何阴影投射物时统一绑定该 `E_R32_SFLOAT` 兜底纹理，实际阴影渲染附件仍使用 `E_D32_SFLOAT`；
  - 用户 `.tex`（`Texture2D`）按 `(assetPath, contentHash/ticks)` 懒上传并缓存 `GPUTexture`，热重载修改贴图自动更新；每个材质缓存 `ShaderStruct`（仅在贴图句柄变更时 `SetImage`），稳态 `structAllocs == 0`。

### D4: 与 `ANIM-01` / `ANIM-02` 的自然衔接
- `ForwardPbr.slang` 的核心 BRDF 与 3×3 PCF 阴影函数抽入 `Packages/Rendering/Resources/Shaders/PbrCommon.hslang`，确保静态网格与后续/当前蒙皮网格可共用同一套光照与阴影公式；
- `ForwardPbrRenderer` 消费标准 `Mesh`（兼容 `CAMH v1` 交错流与 `CAMH v2` 分离 `PositionStream` + `AttributeStream`），且 `MaterialSlot` 贴图路径可直接供工程代码或用户 `.mat` 引用。

## Risks / Trade-offs

- **双后端纯深度 Pass 与深度纹理采样细节**：Vulkan 与 D3D12 在 depth-only render pass（`colors.Length == 0`）、图像布局从 `DepthStencilAttachment` 切到 `ShaderReadOnly`、以及 NDC Y 轴翻转上极易出现平台差异。对策：专门在 `Tools/check_forward_pbr.py` 中对 Vulkan & D3D12 双后端在 `RelWithDebInfo` 与 `Debug`（Validation Layer 全开）下实测阴影投射区与受光区像素差值，用真值把双后端 Y 翻转和偏置钉死。
- **单张正交阴影图覆盖范围**：单张 `2048×2048` 正交阴影图在超大开放世界场景精度有限，但这符合用户“先做基础前向 PBR + 主光源阴影、不过度细扣”的明确边界；后续需要大世界精度时只需升级为 CSM，上层 `.mat` 与 `DirectionalLight` 契约完全兼容。
