# Design: 前向多光源、程序化天空/环境光照与 HDR/ACES 后处理管线（RENDER-03）

## 1. 设计目标与硬约束

- **零 C++ 绑定锁变更**：复用原生双后端既有 `ETextureFormat::E_R16G16B16A16_SFLOAT`、`GPUGraph` 瞬态/外部纹理、`StructuredBuffer` 与 `ScheduleData`，不改动 `Interface/` 与 `Tools/CodeGen/*.lock`。仅在 `D3D12RenderBackend/private/GPUGraph/GPUPipelineInstance.cpp` 修正 1 行既有状态映射缺陷（`DepthWriteMask` 此前硬编码为 `D3D12_DEPTH_WRITE_MASK_ALL`，改为按 `depthStencilStates.depthWriteEnable` 映射 `ALL` / `ZERO` 与 Vulkan 对齐，不涉及任何接口或绑定锁变更）。
- **`PKG-03` 严格隔离**：`Packages/Rendering` 不引用 `Cascaded.Animation`、`Scripting.Editor` 或任何原生包；2D 工程保持零载荷。
- **稳态零分配与单图合批**：全部 Pass（Pass 1 阴影深度 → Pass 2 静态/蒙皮 HDR 前向 PBR + 程序化天空 → Pass 3 可选半分辨率 Bloom 提取/模糊 → Pass 4 全屏 HDR ToneMapping 输出）全部录制在单帧 `frame.Graph` 内，稳态 `LastExtraUploadSubmissions == 0`、`LastShaderStructAllocations == 0`。
- **向后兼容**：默认无 `EnvironmentLighting`、无 `PointLight`/`SpotLight` 的旧场景保持与 `RENDER-01/02` 9 项既有像素真值完全一致（`BloomIntensity = 0` 自动旁路 Bloom，`RenderSky = false` 时沿用清屏色背景，线性 HDR → ACES → sRGB 数值路径数学等价）。

## 2. 场景组件与数据布局（D1）

在 `Packages/Rendering/LightingComponents.cs` 中以 `[SceneComponent]` 纯加法新增三个组件（仍由 `RenderingSceneComponents.Register` 一键登记，Roslyn `ComponentGenerator` 自动生成强类型编解码与有限值校验）：

1. **`PointLight`**（`cascaded.rendering.point_light`, Version = 1）：
   - `Vector3 Color = Vector3.One`
   - `float Intensity = 8.0f`
   - `float Range = 10.0f`
   - `bool Enabled = true`
   - 世界位置由 `SceneTransformMath.SolveWorldMatrices(scene)` 解算（支持父子层级跟随）。
2. **`SpotLight`**（`cascaded.rendering.spot_light`, Version = 1）：
   - `Vector3 Color = Vector3.One`
   - `float Intensity = 12.0f`
   - `float Range = 14.0f`
   - `float InnerConeDegrees = 20.0f`
   - `float OuterConeDegrees = 35.0f`
   - `bool Enabled = true`
   - 世界位置与世界照射方向均由 `SceneTransformMath.SolveWorldMatrices(scene)` 解算（取世界旋转应用于局部前向 `(0, 0, -1)`，支持父子层级跟随）。
3. **`EnvironmentLighting`**（`cascaded.rendering.environment_lighting`, Version = 1）：
   - `Vector3 SkyZenithColor = new(0.14f, 0.30f, 0.62f)`
   - `Vector3 SkyHorizonColor = new(0.55f, 0.70f, 0.88f)`
   - `Vector3 GroundColor = new(0.16f, 0.14f, 0.12f)`
   - `float EnvironmentIntensity = 1.0f`
   - `float SunDiskSize = 0.025f`
   - `bool RenderSky = true`
   - `float Exposure = 1.0f`
   - `float BloomThreshold = 1.25f`
   - `float BloomIntensity = 0.0f`（显式 > 0 时启用 Bloom，默认 0 保持零额外 Pass 与旧场景一致）

## 3. GPU 缓冲与着色器契约（D2）

### 3.1 `PbrSceneLight` 扩展（320 B，16 B 对齐）
在既有 208 B 字段后顺序追加 7 个 `float4`（112 B，合计 **320 B**，严格 16 B 对齐，CPU `SceneLightUniform` `Size = 320` / `Stride = 320` 与 `PbrCommon.hslang` 逐字段对应）：
- `float4x4 invViewProj`（offset `208`，64 B）：供 `SkyAtmosphere.slang` 从 NDC 重建世界空间射线；
- `float4 skyZenithEnvIntensity`（offset `272`，16 B）：`rgb` = 天顶色，`w` = `environmentIntensity`（无 `EnvironmentLighting` 时为 `0`，回退旧常数半球环境光兼容 `RENDER-01/02` 像素真值）；
- `float4 skyHorizonSunDisk`（offset `288`，16 B）：`rgb` = 地平线色，`w` = `sunDiskSize`；
- `float4 groundColorLocalLightCount`（offset `304`，16 B）：`rgb` = 地面反射色，`w` = 活跃局部光数量 `localLightCount`（`0..32`）。

### 3.2 `PbrLocalLight` 结构化缓冲（64 B/项，上限 `MaxLocalLights = 32`）
```hlsl
struct PbrLocalLight
{
    float4 positionRange;      // xyz: world pos, w: max range (> 0)
    float4 colorIntensity;     // rgb: linear color, w: intensity
    float4 directionType;      // xyz: normalized travel dir (spot), w: 0=Point, 1=Spot
    float4 spotCosParams;      // x: cos(outer), y: 1 / max(cos(inner)-cos(outer), 1e-4), z/w: reserved
};
```
- `ForwardPbrRenderer` 预分配固定容量 `MaxLocalLights = 32`（`2048 B`）的 `localLightBuffer`（首帧创建，稳态零重分配，通过 `frame.Graph.ScheduleData` 上传，至少上传 1 条零强度哑元避免空缓冲绑定）；
- 收集局部光时按实体 ID 字典序（或场景顺序）确定性截断至 32 盏，过滤 `Enabled == false`、`Intensity <= 0` 或 `Range <= 0` 及非有限值；
- 衰减公式（光滑窗口 + 平方反比，无距离 0 除零奇点）：
  `float ratio = dist / range; float win = saturate(1.0 - ratio * ratio * ratio * ratio); float atten = (win * win) / (dist * dist + 1.0);`
- 聚光锥衰减：`cosTheta = dot(dirToFrag, spotDir); float cone = saturate((cosTheta - cosOuter) * invCosSpan); cone *= cone;`。

### 3.3 解析天空与 IBL（`PbrCommon.hslang` + `SkyAtmosphere.slang`）
- `PbrEvaluateSkyColor(float3 dir, PbrSceneLight light)`：
  - `dir.y >= 0`：按 `pow(saturate(dir.y), 0.55)` 在 `skyHorizon` 与 `skyZenith` 间插值，并叠加沿 `-lightDir` 方向的柔和太阳盘/米氏光晕；
  - `dir.y < 0`：按 `pow(saturate(-dir.y), 0.5)` 在 `skyHorizon` 与 `groundColor` 间过渡。
- `PbrEvaluateEnvironmentIbl(albedo, metallic, roughness, n, v, light)`：
  - 当 `environmentIntensity > 0`：
    - 漫反射环境项：按 `n.y` 采样天顶/地平线/地面平滑辐照度，乘 `(1 - F_roughness) * (1 - metallic) * albedo`；
    - 镜面环境项：按反射向量 `r = reflect(-v, n)` 与粗糙度混合锐利天空采样和宽范围平均天空色（模拟预过滤环境贴图粗糙度降采样），乘以 Schlick-Roughness Fresnel（`F0 = lerp(0.04, albedo, metallic)`）与能量守恒系数，使 `metallic=1, roughness=0.15` 的金属球/盔甲清晰反射天空与太阳高光；
  - 当 `environmentIntensity <= 0`（旧场景无 `EnvironmentLighting`）：完全走原有 `ambientColor * lerp(0.65, 1.0, hemi) * albedo * (1 - metallic * 0.5)` 兼容路径，保障 `RENDER-01/02` 9 项像素真值零漂移！

## 4. 单图 HDR 管线与后处理 Pass 编排（D3）

单帧 `frame.Graph` Pass 顺序（零额外 Submit）：
1. **Pass 1（Shadow Depth，2048×2048 `E_D32_SFLOAT` + `E_R32_SFLOAT`）**：保持现有静态 + 蒙皮双流阴影深度写入不变；
2. **Pass 2（HDR Opaque Forward + Sky，目标 `forward_pbr_hdr_color` `E_R16G16B16A16_SFLOAT` + `forward_pbr_depth` `E_D32_SFLOAT`）**：
   - 将 `forward_pbr_hdr_color` 清屏为 `(0, 0, 0, 0)`（`alpha = 0` 标记未被几何或天空覆盖的背景像素）；
   - 渲染全部静态与蒙皮 PBR 物体（输出未截断线性 HDR 辐射度与 `alpha = 1.0`，不再在 `PbrShadeSurface` 内做 ACES/sRGB）；
   - 当 `RenderSky == true` 时，在同一 HDR 目标上用深度测试 `ECompareOp.eLEqual`、关闭深度写入（`depthWriteEnable = false`）绘制全屏三角形 `SkyAtmosphere.slang`（`z = 1.0`，输出天空 HDR 色与 `alpha = 1.0`，仅填充未被不透明物体覆盖的天空像素）；当仅需绘制天空（无网格绘制项）时不得走原有空场景提前返回分支；
   - 注意：`ForwardPbr.slang` 与 `ForwardPbrSkinned.slang` 各自的参数块新增 `StructuredBuffer<PbrLocalLight> localLights` 绑定。
3. **Pass 3（可选轻量 Bloom，仅当 `BloomIntensity > 0`）**：
   - 3a（Half-res Bright Extract，`forward_pbr_bloom_a` `E_R16G16B16A16_SFLOAT`）：`BloomFilter.slang` 对 `hdr.a > 0` 像素提取亮度超过 `BloomThreshold` 的柔和膝部超亮像素；
   - 3b（Half-res Horizontal Blur → `forward_pbr_bloom_b`）& 3c（Vertical Blur → `forward_pbr_bloom_a`）：9-tap 可分离高斯模糊；
   - 当 `BloomIntensity <= 0` 时完全跳过 Pass 3，ToneMap 绑定 1×1 黑纹理占位。
4. **Pass 4（Fullscreen ToneMap → 视口目标 `frame.Color`）**：
   - `PostProcessToneMap.slang` 采样 `hdrColor` 与 `bloomTex`：
     - 当 `hdr.a > 0.5`（命中几何或程序化天空）：执行 `linear = (hdr.rgb + bloom * bloomIntensity) * exposure` → `PbrAcesFilm(linear)` → `PbrLinearToSrgb(...)` 输出至 `frame.Color`；
     - 当 `hdr.a <= 0.5`（未启用天空的背景像素）：
       - 若 `ClearColorTarget == true`：直接输出原 `clearColor`（叠加微弱 `bloom` 若 `bloomIntensity > 0`），避免对旧清屏色做二次 ACES+sRGB 漂移，100% 保持既有 `RENDER-01/02` 背景色；
       - 若 `ClearColorTarget == false`：`frame.Color` 按 `EAttachmentLoadOp.eLoad` 保留既有内容，背景像素（且无 bloom）直接 `discard`，不覆盖先前 Pass 绘制的像素。
   - **关键细节**：`forward_pbr_hdr_color`、`forward_pbr_bloom_a/b` 均按视口分辨率变化懒重建（缓存尺寸匹配时零重建），稳态帧 `ShaderStruct` 全部缓存复用，保持 `LastShaderStructAllocations == 0`。

## 5. `ActionVerticalSlice3D` 接入与验证计划（D4）

- 将更新后的 `PbrCommon.hslang`、`ForwardPbr.slang`、`ForwardPbrSkinned.slang` 及新增 `SkyAtmosphere.slang`、`BloomFilter.slang`、`PostProcessToneMap.slang` 同步至 `Samples/ActionVerticalSlice3D/CAResources/Shaders/`（与 `Packages/Rendering/Resources/Shaders/` 逐字节一致）；
- 在 `Samples/ActionVerticalSlice3D/build.py` 的 `Arena.scene` 中新增 `EnvironmentLighting`（天蓝天顶 + 暖地平线 + 温和 `BloomIntensity = 0.18`）以及 2 盏局部光（立柱旁暖橙 `PointLight` + 斜坡入口冷白 `SpotLight`）；
- 同步更新 `Tools/check_action_vertical_slice.py` 的天空像素分类器以识别真实的渐变天空（同时保留角色、阴影、立柱、HUD 与跨后端一致性的全部原有断言强度）；
- **扩展验收**：
  - `Test/GameInputTests/ForwardPbrTests.cs`：新增 `PointLight`/`SpotLight`/`EnvironmentLighting` 序列化、NaN 拒绝、衰减/锥角/天空/IBL CPU 数值单测、32 盏上限截断与 PKG-03 零耦合断言；
  - `Tools/check_forward_pbr.py`：保留全部既有 9 项断言不削弱，新增检查 `10/12`（点光+聚光彩色照明与距离/锥角衰减真值）、`11/12`（程序化天空背景 + 高金属度球体 IBL 环境反射真值）、`12/12`（HDR `RGBA16F` 超 1.0 辐射度曝光调节 + Bloom 光晕扩散真值，且 Vulkan/D3D12 跨后端像素一致、稳态 `extraSubmits=0 / structAllocs=0`、Debug Validation Layer 0 报错）。
