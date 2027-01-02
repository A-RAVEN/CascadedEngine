# Tasks: 前向多光源、程序化天空/环境光照与 HDR/ACES 后处理管线（RENDER-03）

## 1. 场景组件与 CPU 数学/收集（`Packages/Rendering`）
- [x] 1.1 在 `Packages/Rendering/LightingComponents.cs` 新增 `[SceneComponent]` `PointLight`（`cascaded.rendering.point_light` v1）、`SpotLight`（`cascaded.rendering.spot_light` v1）与 `EnvironmentLighting`（`cascaded.rendering.environment_lighting` v1），确认 `RenderingSceneComponents.Register` 幂等登记且拒绝 NaN/Inf。
- [x] 1.2 在 `Packages/Rendering/ForwardPbrRenderer.cs` 扩展 `SceneLightUniform`（**320 B**，含 `InvViewProj`、天顶/地平线/地面色、环境强度、太阳盘尺寸、局部光数量）与 `LocalLightUniform`（64 B，上限 `MaxLocalLights = 32`），复用 `SceneTransformMath.SolveWorldMatrices(scene)` 确定性收集父子层级中活跃局部光的世界位置与方向，经 `localLightBuffer` 同图 `ScheduleData` 上传。
- [x] 1.3 修正 `D3D12RenderBackend/private/GPUGraph/GPUPipelineInstance.cpp` 中 `DepthWriteMask` 硬编码为按 `depthStencilStates.depthWriteEnable` 映射 `D3D12_DEPTH_WRITE_MASK_ALL` / `D3D12_DEPTH_WRITE_MASK_ZERO`（与 Vulkan 对齐，零接口/绑定锁变更）。

## 2. 着色器与单图 HDR/Sky/Bloom/ToneMap 管线（`Packages/Rendering`）
- [x] 2.1 升级 `Packages/Rendering/Resources/Shaders/PbrCommon.hslang`：扩展 `PbrSceneLight`、新增 `PbrLocalLight` 局部光 Cook-Torrance + 光滑窗口衰减 + 聚光锥衰减、`PbrEvaluateSkyColor`、`PbrFresnelSchlickRoughness` 与 `PbrEvaluateEnvironmentIbl`；`PbrShadeSurface` 改为输出未截断线性 HDR 辐射度（无 `EnvironmentLighting` 时走原常数环境光兼容路径）。
- [x] 2.2 更新 `ForwardPbr.slang` 与 `ForwardPbrSkinned.slang` 接入 `localLights` 结构化缓冲并输出线性 HDR 辐射度至 `E_R16G16B16A16_SFLOAT` 目标。
- [x] 2.3 新增 `Packages/Rendering/Resources/Shaders/SkyAtmosphere.slang`（全屏逆投影天空+太阳盘，深度测试 `ECompareOp.eLEqual`、`depthWriteEnable = false` 仅填背景）、`BloomFilter.slang`（半分辨率亮部提取 + 可分离水平/垂直模糊）与 `PostProcessToneMap.slang`（对 `hdr.a > 0.5` 执行曝光 + Bloom 叠加 + ACES + Linear→sRGB；对 `hdr.a <= 0.5` 在 `ClearColorTarget=true` 时保真输出原 `clearColor`、在 `ClearColorTarget=false` 时 `discard` 保留既有 `frame.Color`），双后端（Vulkan SPIR-V & D3D12 DXIL）零警告编译。
- [x] 2.4 在 `ForwardPbrRenderer.cs` 编排单帧 `frame.Graph`：Pass 1 阴影深度 → Pass 2 静态/蒙皮 HDR + 可选天空（有天空时不得空场景早退）→ Pass 3 可选半分辨率 Bloom（`BloomIntensity <= 0` 零 Pass 旁路）→ Pass 4 全屏 ToneMap 写回 `frame.Color`；按尺寸懒建离屏纹理并缓存 `ShaderStruct`，保证稳态 `LastExtraUploadSubmissions == 0`、`LastShaderStructAllocations == 0`。

## 3. SDK 审计与 `ActionVerticalSlice3D` 样板接入
- [x] 3.1 更新 `Tools/stage_engine_sdk.py` 打包并审计 `SkyAtmosphere.slang`、`BloomFilter.slang` 与 `PostProcessToneMap.slang`。
- [x] 3.2 同步全部渲染着色器至 `Samples/ActionVerticalSlice3D/CAResources/Shaders/`（逐字节一致），在 `Samples/ActionVerticalSlice3D/build.py` 的 `Arena.scene` 中配置 `EnvironmentLighting`、暖色 `PointLight` 与斜坡引导 `SpotLight`，并同步更新 `Tools/check_action_vertical_slice.py` 的渐变天空分类器（不削弱角色/立柱/阴影/HUD/跨后端断言）。

## 4. 单元测试、双后端像素真值与全量验收
- [x] 4.1 扩展 `Test/GameInputTests/ForwardPbrTests.cs`：新增 `PointLight`/`SpotLight`/`EnvironmentLighting` 序列化、NaN 拒绝、32 盏上限截断、衰减与天空/IBL 数学单测、`PKG-03` 零耦合校验。
- [x] 4.2 扩展 `Tools/check_forward_pbr.py`（保留全部既有 9 项断言零削弱）：新增 `10/12` 点光+聚光彩色衰减真值、`11/12` 天空背景+金属 IBL 反射真值、`12/12` HDR 曝光+Bloom 泛光扩散与 `BloomIntensity=0` 旁路真值，验证 Vulkan/D3D12 像素一致、`extraSubmits=0`、`structAllocs=0`、Debug Validation Layer 0 报错。
- [x] 4.3 运行双配置 `build.py`、`check_interface_encapsulation.py`、`GameInputTests`（Release/Debug）、`check_forward_pbr.py`（RelWithDebInfo/Debug）、`check_skeletal_animation.py` 与 `check_action_vertical_slice.py`（确认零回归且 `interface-ids.lock`/`binding-methods.lock` 零变更），将完整实测记录写入 `evidence/verification.md`。
