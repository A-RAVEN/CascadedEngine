# basic-forward-pbr-lighting-and-shadows Specification

## Purpose
定义纯托管可选包 `Packages/Rendering` 的 `PbrMaterial`（`.mat`）、`DirectionalLight` / `PbrMaterialBinding` 组件、同图单光源阴影贴图 Pass + 前向 Cook-Torrance PBR 着色 + BaseColor/Normal/MetallicRoughness 贴图采样与兜底纹理契约，以及双后端像素真值验收标准（RENDER-01）。

## Requirements

### Requirement: 纯托管可选 PBR 渲染包、材质资产与主光源组件

引擎 MUST 提供纯托管可选包 `Packages/Rendering`（`Cascaded.Rendering.dll`，零 C++ `CA_BIND()` 绑定锁变更，2D 工程不引用时 `PKG-03` 导出零携带）：
- 定义 `[AssetType("cascaded.rendering.pbr", Version = 1, Extension = ".mat")]` `PbrMaterial`（`.mat` JSON 资产，永不写入 `AssetArtifacts.json`），支持 `BaseColorFactor`、`MetallicFactor`、`RoughnessFactor`、`AlphaCutoff`、`DoubleSided`、`CastShadows`、`ReceiveShadows` 及 `BaseColorTexture` / `NormalTexture` / `MetallicRoughnessTexture` 三组标准 `AssetRef<Texture2D>` 双写引用；
- 定义 `[SceneComponent]` `DirectionalLight`（主方向光颜色、强度、环境光及正交阴影参数）与 `PbrMaterialBinding`（`AssetRef<PbrMaterial>`），支持编辑器 Inspector 编辑、公开 `AssetDatabase.ResolveReference/Prepare` 解析（含单根无自冲突与双根同 GUID 严格拒绝）与 `PKG-02 --prune-assets` 传递闭包裁剪（`.scene → .mat → .tex`）。

#### Scenario: PBR 材质与主光源组件序列化往返及 PKG-02 传递裁剪
- **WHEN** 场景实体绑定 `DirectionalLight` 与 `PbrMaterialBinding`（指向引用 `Albedo.tex` 的 `Hero.mat`），同时工程中存在未被引用的 `Unused.mat` 与 `Unused.tex` 并执行 `Tools/export_standalone.py --prune-assets`
- **THEN** 场景与材质往返后 `AssetRef` GUID 与参数 MUST 完整保留；导出包 MUST 携带 `Hero.mat` 与 `Albedo.tex` 且裁掉 `Unused.mat` 与 `Unused.tex`；干净 2D 工程导出 MUST 零携带 `Cascaded.Rendering.dll`

### Requirement: 同图前向 PBR 着色、贴图采样与主方向光实时阴影

`ForwardPbrRenderer` MUST 在单帧 `frame.Graph` 内完成「主方向光阴影深度 Pass → HDR 前向 PBR（静态+蒙皮）与可选天空 Pass → 可选半分辨率 Bloom Pass → 全屏 ACES/sRGB ToneMapping 输出 Pass」（额外 GPU 同步提交 = `0`，稳态 `ShaderStruct` 分配 = `0`）：
- 支持 `BaseColor`（sRGB→Linear）、`Normal`（切线空间法线贴图，缺失切线标记 `w = 0` 或退化时安全回退顶点法线）与 `MetallicRoughness`（G=Roughness, B=Metallic）贴图真实采样，并在贴图槽未绑定或无阴影投射物时自动回退内置 `1×1` 兜底纹理（白图 / 平坦法线图 / `E_R32_SFLOAT` 深度 `1.0` 兜底图），永不崩溃、稳态不逐帧穿透重传；
- 实现 Cook-Torrance GGX 镜面反射 + Lambert 漫反射 + `DoubleSided` 背面剔除与 `SV_IsFrontFace` 背面法线翻转 + 3×3 PCF 软阴影（Opaque 位置流快速路径 + AlphaTest 3 流一致片元裁剪 + 几何法线/深度偏置与阴影视锥外安全恒亮保护）+ 最多 32 盏 `PointLight`/`SpotLight` 局部光源 + 解析天空/IBL 环境光 + `E_R16G16B16A16_SFLOAT` HDR 辐射累积与 ACES 色调映射；
- 在未挂载 `EnvironmentLighting` 与局部光源的既有场景上保持与原 9 项静/蒙皮像素真值完全兼容；在 Vulkan 与 D3D12 双后端（`RelWithDebInfo` 与 `Debug` Validation Layer）编译零警告、运行零校验错误且渲染结果一致。

#### Scenario: 双后端贴图采样、金属度对比与主光源阴影像素真值验证
- **WHEN** 在独立测试工程中渲染包含红绿双色棋盘格贴图物体、金属球与粗糙漫反射球对比、切线空间法线贴图对比、`MetallicRoughnessTexture` 驱动球对比、以及实体遮挡物与 `AlphaCutoff=0.5` 镂空遮挡物在主方向光下的投影接收面，并分别在 Vulkan 与 D3D12 导出执行
- **THEN** 贴图物体的不同 UV 象限像素 MUST 精确呈现对应红/绿采样色而非纯色兜底；法线贴图、金属粗糙度贴图与镂空阴影均 MUST 达到双后端一致像素真值；遮挡物投射在接收面上的阴影区亮度 MUST 显著低于受光区（两后端一致且无翻转错位）；稳态帧 `extraSubmits == 0` 且 `structAllocs == 0`，Debug Validation Layer 错误数为 `0`
