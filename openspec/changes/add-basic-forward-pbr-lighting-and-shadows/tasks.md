# Tasks: add-basic-forward-pbr-lighting-and-shadows (`RENDER-01`)

## 1. Optional Rendering Package, PBR Material Asset & Directional Light Components

- [ ] 1.1 [US1] 新增纯托管可选包 `Packages/Rendering/Cascaded.Rendering.csproj`（零 C++ 绑定锁变更），并在 `Tools/stage_engine_sdk.py`（`SUPPORTED_PACKAGES`）、`Tools/cascaded_project.py`（`CANONICAL_PACKAGES` 与包着色器复制链）、`sdk/msbuild/Cascaded.Game.targets` 及 `Test/GameInputTests/GameInputTests.csproj`（增加 `ProjectReference`）同步登记，保证 2D 工程 `PKG-03` 导出零携带。
- [ ] 1.2 [US1] 在 `Packages/Rendering/` 实现 `[AssetType("cascaded.rendering.pbr", Version = 1, Extension = ".mat")]` `PbrMaterial`（`.mat`：BaseColor/Normal/MetallicRoughness `AssetRef<Texture2D>` 与 PBR 参数）、`[SceneComponent]` `DirectionalLight` 与 `PbrMaterialBinding`，并补齐工程侧 `IProjectSceneComponents` 注册辅助及 `GltfFormatParser.cs`/`ModelAssetCompiler.cs` 缺失切线 `w = 0` 标记；确认 `Cascaded.AssetGenerator` 生成编解码、编辑器 `AssetInspector` 可直接编辑/拖放 `.tex` 且 `ASSET-06` 不将 `.mat` 写入 `AssetArtifacts.json`。

## 2. Single-Graph Forward PBR & Main Directional Shadow Map Pipeline

- [ ] 2.1 [US2] 编写双后端着色器 `Packages/Rendering/Resources/Shaders/PbrCommon.hslang`、`ShadowDepth.slang`（保留片元入口，Opaque 位置流快速路径 + AlphaTest UV/BaseColor 裁剪路径）与 `ForwardPbr.slang`（Cook-Torrance GGX + Lambert + sRGB BaseColor / Tangent-Space Normal 退化回退 / MetallicRoughness 采样 + 3×3 PCF 主光源软阴影 + 半球环境光 + ACES 色调映射 + AlphaTest 裁剪），验证 Vulkan SPIR-V 与 D3D12 DXIL 编译零警告。
- [ ] 2.2 [US2] 实现 `Packages/Rendering/ForwardPbrRenderer.cs`（并经 `IProjectRendering.RegisterPipelines` → `RegisterGraph` 接入）：懒上传 `1×1` 白图/平坦法线图与 `E_R32_SFLOAT`（`1.0f`）兜底阴影图及用户 `Texture2D` 缓存；在单帧 `frame.Graph` 内串接 Pass 1（`2048×2048` `E_D32_SFLOAT` 正交主光源阴影深度图，显式开启深度测试/写入与 `eLess`，Texel Snapping，无投射物或关阴影时绑定 `E_R32_SFLOAT` 兜底图）与 Pass 2（前向 PBR 着色，兼容 `CAMH v1/v2`），实现 `extraSubmits == 0` 与稳态 `structAllocs == 0`。

## 3. Verification, Dual-Backend Pixel Oracle & Gates

- [ ] 3.1 [US1-2] 在 `Test/GameInputTests/` 新增 `ForwardPbrTests.cs` 并接入 `Program.Main()`：验证 `PbrMaterial`/`DirectionalLight`/`PbrMaterialBinding` 序列化往返、主光正交投影矩阵与世界→阴影 UV 映射、`PKG-02` `.scene → .mat → .tex` 传递闭包裁剪与未引用材质/贴图剔除。
- [ ] 3.2 [US1-2] 新增双后端 GPU 像素真值回归脚本 `Tools/check_forward_pbr.py`（支持 `--config RelWithDebInfo|Debug`）：验证 SDK 打包、`ForwardPbr.slang`/`ShadowDepth.slang` 零警告编译、真实 PNG 贴图 UV 采样色块、金属 vs 粗糙高光对比、主方向光遮挡阴影区显著变暗、稳态 `extraSubmits=0`/`structAllocs=0`、Debug Validation Layer 0 报错、`--background-input` 0 抢焦点及 `PKG-03` 2D 零 `Cascaded.Rendering.dll` 泄漏；完成双配置构建（验证绑定锁 0 变更）、双配置 `check_interface_encapsulation.py`、全套门禁与双独立复审后归档。
