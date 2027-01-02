# Proposal: 前向多光源、程序化天空/环境光照与 HDR/ACES 后处理管线（RENDER-03）

## Why

`RENDER-01` / `RENDER-02` 已在 `Packages/Rendering` 中打通静态与蒙皮网格的单 `frame.Graph` 前向 PBR 与主方向光 PCF 阴影，但当前仍存在三处明显的视觉与创作瓶颈：
1. 场景仅有 1 盏主方向光与常数 `AmbientColor`，无法放置点光源（火把、路灯、技能发光）或聚光灯（探照灯、室内筒灯）；
2. 缺少程序化天空与解析环境反射（IBL），高金属度/低粗糙度材质在背光面容易偏暗失真；
3. 光照着色直接在 UNORM8 视口目标上逐物体做 ACES 映射并截断，无法进行真实 HDR 辐射累积、场景级曝光调节与高光泛光（Bloom）。

原生 Vulkan 与 D3D12 后端均已完整支持 `ETextureFormat::E_R16G16B16A16_SFLOAT`，因此可以在 **零 C++ 接口/绑定锁变更** 与保持 `PKG-03` 零耦合的前提下，将 `ForwardPbrRenderer` 升级为完整的多光源 + 天空/IBL + 真实 HDR 后处理前向管线。

## What Changes

1. **多光源场景组件与结构化缓冲（`Packages/Rendering`）**：
   - 在 `Packages/Rendering/LightingComponents.cs` 新增 `[SceneComponent]` 强类型组件：`PointLight`（`cascaded.rendering.point_light` v1，颜色/强度/衰减半径/开关）、`SpotLight`（`cascaded.rendering.spot_light` v1，颜色/强度/半径/内外锥角/开关，方向沿用实体 `Transform.Rotation` 前向）与 `EnvironmentLighting`（`cascaded.rendering.environment_lighting` v1，天顶/地平线/地面色、环境光强度、太阳盘尺寸、天空开关、曝光 `Exposure`、Bloom 阈值与强度）；
   - `ForwardPbrRenderer` 收集场景中的活跃点光与聚光（上限 `MaxLocalLights = 32`，稳定确定性排序），经 `StructuredBuffer<PbrLocalLight>`（64 B/项）通过当帧 `frame.Graph.ScheduleData` 同图上传，供静态 `ForwardPbr.slang` 与蒙皮 `ForwardPbrSkinned.slang` 共享的 `PbrShadeSurface` 统一求值。
2. **程序化天空背景与解析 IBL 环境光照**：
   - 在 `Packages/Rendering/Resources/Shaders/PbrCommon.hslang` 新增 `PbrEvaluateSkyColor`、`PbrFresnelSchlickRoughness` 与 `PbrEvaluateEnvironmentIbl`（半球天空/地面漫反射辐照 + 按粗糙度与视角反射向量求值的解析天空/地平线/太阳镜面环境项），使高金属度材质呈现真实天空与地平线反射；
   - 新增全屏背景着色器 `Packages/Rendering/Resources/Shaders/SkyAtmosphere.slang`（按相机逆视图投影重建世界射线，渲染天顶-地平线-地面渐变与主方向光太阳盘），当 `EnvironmentLighting.RenderSky` 开启时在 HDR 目标上无几何开销绘制天空背景。
3. **真实 `E_R16G16B16A16_SFLOAT` HDR 离屏目标与单图后处理（ToneMap + 可选轻量 Bloom）**：
   - `ForwardPbr.slang` 与 `ForwardPbrSkinned.slang` 改为输出未截断的线性 HDR 辐射度至 `frame.Graph` 管理的 `E_R16G16B16A16_SFLOAT` 颜色纹理（`forward_pbr_hdr_color`）；
   - 新增 `Packages/Rendering/Resources/Shaders/PostProcessToneMap.slang` 与轻量 `Packages/Rendering/Resources/Shaders/BloomFilter.slang`（半分辨率亮部提取 + 可分离水平/垂直高斯模糊；当 `BloomIntensity <= 0` 时零额外 Pass 自动旁路）；最终全屏 ToneMap Pass 执行 `(hdr + bloom * bloomIntensity) * exposure → PbrAcesFilm → PbrLinearToSrgb` 写回视口输出目标；
   - 保持 `ForwardPbrRenderer` 稳态零 `ShaderStruct` 分配（`LastShaderStructAllocations == 0`）与零额外同步提交（`LastExtraUploadSubmissions == 0`），缺省参数兼容全部既有 9 项 `RENDER-01/02` 像素真值。
4. **SDK 打包与 `ActionVerticalSlice3D` 样板接入**：
   - 更新 `Tools/stage_engine_sdk.py` 打包并审计新增着色器（`SkyAtmosphere.slang`、`BloomFilter.slang`、`PostProcessToneMap.slang`）；
   - 同步着色器并升级 `Samples/ActionVerticalSlice3D` 的 `Arena.scene`（增加 `EnvironmentLighting`、竞技场暖色 `PointLight` 与斜坡引导 `SpotLight`），在不破坏既有四阶段门禁的前提下验证真实多光源 + 天空 + HDR 画面。

## Non-goals

- 不做延迟渲染（Deferred）、Forward+ 分块剔除（Tiled/Clustered Light Culling）或超过 32 盏动态光源；
- 不做点光/聚光阴影贴图（Cube/Atlas Shadows）或多级联阴影（CSM），阴影仍聚焦单一主方向光 2048×2048 3×3 PCF；
- 不做贴图导入式 HDRI `.hdr`/`.exr` 环境立方体烘焙管线（本批采用零资产依赖的程序化解析天空/IBL，后续可无缝扩展 Cubemap）；
- 不做 SSAO、SSR、TAA、景深、动态模糊或自动曝光直方图；
- 不新增或修改任何 C++ `CA_BIND()` 绑定接口（`Tools/CodeGen/interface-ids.lock` 与 `binding-methods.lock` 零变更）。

## Capabilities

### New Capabilities
- `forward-multilight-ibl-and-hdr-post`: 定义 `Packages/Rendering` 的多光源组件（`PointLight`/`SpotLight`/`EnvironmentLighting`）、解析天空/IBL 环境光照与单图 `RGBA16F` HDR + ToneMapping/Bloom 后处理契约。

### Modified Capabilities
- `basic-forward-pbr-lighting-and-shadows`: `ForwardPbrRenderer` 扩展为在单 `frame.Graph` 内先渲染至 `E_R16G16B16A16_SFLOAT` HDR 离屏目标、再经全屏 ToneMapping（与可选 Bloom）Pass 输出至视口目标，并保持既有 9 项静态/蒙皮 PBR 像素与零分配约束。

## Impact

- **受影响模块**：`Packages/Rendering/`、`Tools/stage_engine_sdk.py`、`Tools/check_forward_pbr.py`、`Test/GameInputTests/ForwardPbrTests.cs`、`Samples/ActionVerticalSlice3D/{CAResources/Shaders/,build.py,CAAssets/Scenes/Arena.scene}`。
- **封装与兼容**：`Cascaded.Rendering.dll` 仍零引用 `Cascaded.Animation`；`Scripting.Editor` 零引用 `Cascaded.Rendering`；2D 工程 `PKG-03` 零载荷；C++ 原生绑定锁零变更；与 `INPUT-01a` 文件面正交可并行实施。
