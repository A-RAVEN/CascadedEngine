# Tasks: add-gltf-import-and-skeletal-assets (`ANIM-01`)

## 1. Frontend-IR-Backend Pipeline & 1:N Sub-Asset Manifest

- [x] 1.1 [US1] 在 `Scripting/Managed/Assets/` 定义 `IModelFormatParser`、`ImportedSceneIR`（含源坐标系、`ExternalDependencies`、节点、静态/蒙皮网格、Submesh 表面标志、骨骼、动画剪辑、材质槽描述与贴图）与通用 `ModelImportSettings`；将既有 `ObjAutoReimporter` 重构为薄前端 `ObjFormatParser` 接入统一 `ModelAssetCompiler`（严守 `ASSET-06` 禁令不把 `.scene`/`.mat` 写入 `AssetArtifacts.json`，确保现有 `.obj` 回归 100% 一致）。
- [x] 1.2 [US2] 向后兼容升级 `1:N` 全消费链：`AssetTypeCapabilities.cs`（新增 `.skel`/`.anim` 受管二进制产物，保持 `.scene`/`.mat` 禁令不变）、`AssetReimportCapabilities.cs`（多产物返回）、`AssetArtifactManifest.cs`、`AssetMeta.cs`、`AssetIdentityIndex.cs`、`AssetAuthoring.cs`（受管子产物有源/无源均只读保护）、`EditorAssetReimporter.cs`（两类 `I2` 清理：整源删除 vs 重导子键差集清理，保留哈希/非 Play/引用保护；重命名携带完整 `subAssets` 映射；外部 `.bin`/贴图变更路由重导所属 `.gltf`）、`Tools/asset_artifact_manifest.py`、`Tools/cascaded_project.py` 与 `Tools/check_assets.py`（通过 `dependencyGuids` 解析目标骨架清单条目的 `productSha256` 纳入多产物扩展哈希，C#/Python 复算一致且兼容无源稀疏工程校验）。

## 2. Zero-Dependency glTF 2.0 Frontend & Deterministic Runtime Asset Codecs

- [x] 2.1 [US1] 实现零第三方重依赖纯 C# `GltfFormatParser`（支持 `.glb` 与 `.gltf` + 外部/Base64 bin、严格路径防穿越与越界校验、收集外部 `.bin`/贴图至 `ExternalDependencies`、网格 `POSITION/NORMAL/TANGENT/TEXCOORD_0/JOINTS_0/WEIGHTS_0`、骨骼 `skins`/`inverseBindMatrices`、动画 `STEP/LINEAR/CUBICSPLINE`、PBR 材质 `alphaMode`/`doubleSided` 与贴图）。
- [x] 2.2 [US1] 扩展 `CAMH`（`.mesh`：保持 v1 100% 兼容，新增 v2 分离 `Position-Only` 元数据、Submesh `Opaque/AlphaTest/DoubleSided` 标志与可选 24B `SkinStream`），新增确定性 `CASK`（`.skel` 拓扑序骨骼，明确与 `SceneTransformMath.cs` 行向量约定对齐）与 `CAAN`（`.anim` SoA 轨道，`CubicSpline` 按 `(inTangent, value, outTangent)` 三元组存储 + 事件）编解码器；更新 `Scripting/AssetGenerator/AssetGenerator.cs`（`Schema.ReferenceTarget()` 沿用 `Texture2D` 方式识别 `Mesh`/`Skeleton`/`AnimationClip` 避免组件生成 `CASC001`）、补齐 `AssetRef.cs`/`ReferenceFields.cs` 二进制校验与加载分支及 `ModelAssetCompiler` 全量写出。

## 3. Asset Browser Collapsed Sub-Assets, Pruning & Verification

- [x] 3.1 [US3] 升级 `EditorService.cs`、`AssetDisplay.cs`、`EditorProtocol.cs`（`list-assets` / `asset-details` / `extract-subasset`）与 `EditorWeb/src/{assets,protocol}.ts` 实现多产物源默认折叠卡片（含无源稀疏工程聚合）、原地展开子资产、直接拖放至 SceneView/Hierarchy/`ReferenceFields`、搜索直达子资产、Inspector 源 `Import Settings` vs 子资产只读预览与「提取独立副本（Extract）」（输出到受管 `.imported/` 之外）；同步更新 `Tools/export_standalone.py --prune-assets` 支持 `.skel`/`.anim`/蒙皮 `.mesh` 单剪辑粒度裁剪且零 `.glb` 泄漏。
- [x] 3.2 [US1-3] 在 `Test/GameInputTests/` 新增 `ModelImportPipelineTests`（程序化生成合法静态 `.glb`、骨骼多剪辑 `.glb`、带外部 `.bin` 的 `.gltf`、纯动作 `.glb` 与损坏反例 `.glb`，验证前后端解耦、`.scene`/`.mat` 禁令零松动、`1:N` GUID 稳定性与全链索引校验、外部 `.bin` 修改失效重导、`I2` 剪辑差集清理、重命名/删除联动、骨架重映射、Extract 不被重导覆盖与 `PKG-02` 裁剪）；前台双配置构建（验证绑定锁 0 变更）并运行全套静默 + 后台 `--interactive` + 显式 `--input-mode foreground` 门禁后归档。
