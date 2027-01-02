# forward-multilight-ibl-and-hdr-post Specification

## Purpose
定义纯托管可选包 `Packages/Rendering` 的前向多光源场景组件（`PointLight`、`SpotLight`）、程序化天空与解析 IBL 环境光照（`EnvironmentLighting`）以及单 `frame.Graph` `E_R16G16B16A16_SFLOAT` HDR / 曝光 / 可选半分辨率 Bloom / ACES Filmic 后处理管线契约（RENDER-03）。

## Requirements

### Requirement: 前向多光源场景组件与统一结构化缓冲求值
`Packages/Rendering` SHALL 在不改动任何 C++ 绑定锁的前提下提供场景局部光源与环境光照组件，并使静态与蒙皮前向 PBR 路径共享统一多光源计算：
- 提供 `[SceneComponent]` `PointLight`（`cascaded.rendering.point_light`，Version = 1，含颜色、强度、半径、开关）与 `SpotLight`（`cascaded.rendering.spot_light`，Version = 1，含颜色、强度、半径、内外锥角、开关，方向沿实体 `Transform.Rotation` 前向），均由 `RenderingSceneComponents.Register` 登记并拒绝 NaN/Inf 非法参数；
- `ForwardPbrRenderer` MUST 确定性收集活跃点光与聚光（上限 `MaxLocalLights = 32`），通过 `StructuredBuffer<PbrLocalLight>` 在当帧 `frame.Graph.ScheduleData` 同图上传；
- `PbrCommon.hslang` 的 `PbrShadeSurface` MUST 对全部活跃局部光源执行 Cook-Torrance GGX 镜面反射 + Lambert 漫反射求值、光滑范围窗口与距离衰减以及聚光内外锥平滑衰减，静态与蒙皮网格光照表现一致。

#### Scenario: 点光源与聚光灯在 Vulkan 与 D3D12 双后端产生一致彩色照明与衰减
- **WHEN** 在场景中关闭或调暗主方向光，放置一盏红光 `PointLight` 与一盏指向地面的蓝光 `SpotLight`，分别在 Vulkan 与 D3D12 渲染静态与蒙皮接收物体
- **THEN** 距点光近处像素 MUST 显著呈现红色照明且超出 `Range` 后衰减至背景水平；聚光灯锥内区域 MUST 显著呈现蓝色照明且锥外平滑衰减为零；Vulkan 与 D3D12 输出像素一致，稳态 `extraSubmits == 0` 且 `structAllocs == 0`

### Requirement: 程序化天空背景、解析 IBL 环境光照与单图 HDR/ACES/Bloom 后处理
`Packages/Rendering` SHALL 提供 `[SceneComponent]` `EnvironmentLighting`（`cascaded.rendering.environment_lighting`，Version = 1），并将前向渲染升级为单 `frame.Graph` `E_R16G16B16A16_SFLOAT` HDR 管线：
- 当 `EnvironmentLighting.RenderSky` 为真时，`SkyAtmosphere.slang` MUST 在不覆盖已绘制不透明几何像素的前提下绘制天顶-地平线-地面渐变与主方向光太阳盘；
- `PbrCommon.hslang` 的 `PbrEvaluateEnvironmentIbl` MUST 在 `EnvironmentIntensity > 0` 时基于半球天空/地面漫反射辐照与按粗糙度调节的反射向量天空/太阳镜面项计算环境光（使用 Schlick-Roughness Fresnel）；当场景未挂载 `EnvironmentLighting` 时 MUST 回退兼容旧常数半球环境光，保持既有 `RENDER-01/02` 像素真值无漂移；
- 静态与蒙皮前向 Pass MUST 输出未截断线性 HDR 辐射度至 `E_R16G16B16A16_SFLOAT` 离屏缓冲，再由 `PostProcessToneMap.slang` 在同一 `frame.Graph` 内完成曝光乘算、可选半分辨率 `BloomFilter.slang` 泛光叠加（`BloomIntensity <= 0` 时零额外 Pass 旁路）、ACES Filmic 色调映射与线性→sRGB 输出至视口目标；
- Vulkan 与 D3D12 双后端（含 Debug Validation Layer）编译零警告、运行零验证错误且像素一致。

#### Scenario: 天空与金属 IBL 反射、HDR 曝光调节及 Bloom 光晕双后端真值验证
- **WHEN** 场景配置 `EnvironmentLighting`（开启天空、`EnvironmentIntensity = 1.0`）并渲染高金属低粗糙球与高亮自发光/高强光源受光面，分别测试不同 `Exposure` 值以及 `BloomIntensity = 0` vs `BloomIntensity > 0`
- **THEN** 背景像素 MUST 呈现天顶向地平线过渡的天空色而非纯清屏色；低粗糙金属球 MUST 反射可见天空与太阳高光亮度；提高 `Exposure` MUST 使画面亮度按 ACES 曲线单调平滑提升且无硬截断失真；开启 `BloomIntensity > 0` 时超亮区域邻近暗像素 MUST 出现可测泛光扩散，而 `BloomIntensity = 0` 时不执行 Bloom Pass 且无泛光；双后端像素一致且稳态零额外提交与零 `ShaderStruct` 分配
