# Proposal: Decoupled Model/Animation Import Pipeline, glTF 2.0 Frontend & 1:N Sub-Asset Model (`ANIM-01`)

## Why

- 引擎当前仅支持单产物 `.obj` 静态网格导入，且 `ASSET-06` 的 `AssetArtifactManifest` / `.meta` 与导入器均按 **1 源文件 ↔ 1 产物 ↔ 1 GUID** 建模，既无法导入骨骼、蒙皮权重与动画剪辑，也无法处理单个容器源文件（如 `.gltf` / `.glb`，以及未来 `.fbx` / `.usd`）同时包含静态/蒙皮网格、骨骼、多段动画、贴图与预制体层级的多产物场景。
- 若把 `.gltf`/`.glb` 解析直接与引擎 `.mesh`/`.skel`/`.anim` 落盘及 GUID 绑定写死在一起，未来引入 `.fbx` 等新源格式将不得不复制整套输出、坐标系转换、权重归一化、骨架重映射与清单维护代码，并容易造成“一种源格式只能做骨骼模型或只能做静态模型”的分裂。
- 必须在引入 glTF 2.0 之前，先把导入管线重构为 **格式前端（`IModelFormatParser`）→ 统一中间表示（`ImportedSceneIR`）→ 统一编译后端（`ModelAssetCompiler`）** 三层前后端分离架构，并将 `ASSET-06` 平滑升级为向后兼容的 `1:N` 子资产模型与折叠展开式资产浏览器，同时为 `.mesh` 预留光追友好的分离 `Position` 流与 Submesh 语义标志。

## What Changes

1. **前后端分离的模型与动画导入管线（零新 C++ 绑定锁变更）**：
   - **格式前端（`IModelFormatParser`）**：按文件扩展名路由，仅负责将源文件读取并填充至内存态 `ImportedSceneIR`（含源坐标系/单位声明、`Nodes`、`Meshes`、`Skins`、`Animations`、`Materials`、`Textures`），零落盘、零 `.meta`/GUID、零引擎二进制编解码耦合；
     - 新增轻量零重依赖的 **`GltfFormatParser`**（支持 `.gltf` JSON + 外部/Base64 bin 与 `.glb` 2.0 二进制容器，覆盖静态网格、蒙皮网格 `JOINTS_0`/`WEIGHTS_0`、骨骼 `skins` + `inverseBindMatrices`、动画剪辑 `STEP`/`LINEAR`/`CUBICSPLINE`、内嵌/外链 PBR 贴图与节点树）；
     - 将既有 **`.obj` 导入器重构为薄前端 `ObjFormatParser`**，接入同一套 `ImportedSceneIR` 与统一编译后端，验证零输出代码重复且老 `.obj` 回归 100% 一致；
     - 为未来 `.fbx` / 自定义格式保留纯前端注册入口（只需实现 `IModelFormatParser`，无需重写任何输出逻辑）。
   - **统一编译后端（`ModelAssetCompiler`）**：全格式唯一一份，消费 `ImportedSceneIR` + 源 `.meta` 中的 `ModelImportSettings`（`importMeshes` / `importSkeleton` / `importAnimations` / `importAsStatic` / `targetSkeletonGuid` / `scaleFactor`）：
     - 统一执行坐标系/缩放归一化、4 骨骼权重截断归一化、骨骼拓扑排序与环检测、按关节名重映射到外部 `targetSkeletonGuid`（并输出覆盖率与缺失关节告警）；
     - 静态 `.glb` 或开启 `importAsStatic` 时仅导出紧凑静态 `.mesh`（零蒙皮字节、不依赖 `Packages/Animation`）；骨骼 `.glb` 导出带可选蒙皮流的 `.mesh` + `.skel` + `.anim` + `.tex`（全部为机器导入二进制产物，严格遵守 `ASSET-06` 禁令，**不把原生 `EmbeddedHeader` 资产 `.scene`/`.mat` 写进 `AssetArtifacts.json`**；模型节点层级与材质槽描述作为只读模型元数据承载供场景拖放实例化，用户需要编辑材质或场景时经「提取独立副本（Extract）」显式生成受保护的独立 `.mat`/`.scene`）；纯动作 `.glb` 仅导出绑定目标骨架的 `.anim`。
2. **统一运行时资产格式（向后兼容 + 光追就绪）**：
   - **`.mesh`（`CAMH` 向后兼容升级）**：保持现有静态 `CAMH` v1 100% 兼容可读；v2 可选扩展区支持 **蒙皮流**（`ushort4 Joints` + `float4 Weights`）、**光追友好分离 `Position-Only` 视图/偏移元数据** 与 **Submesh 语义标志**（`Opaque` / `AlphaTest` / `DoubleSided`），静态网格零额外蒙皮开销；
   - **`.skel`（`CASK` 确定性二进制）**：拓扑有序扁平数组（`ParentIndices[]` 满足父索引 `<` 子索引、`JointNames[]`、`BindLocalPose[]`、`InverseBindMatrices[]`）；
   - **`.anim`（`CAAN` 确定性二进制）**：SoA 紧凑轨道（`Translation` / `Rotation` / `Scale` 关键帧 + 插值模式，其中 `CubicSpline` 按 glTF 2.0 规范存储 `(inTangent, value, outTangent)` 三元组）、剪辑时长/循环/事件点及目标骨架绑定元数据。
3. **`ASSET-06` `1:N` 子资产清单升级、二进制引用校验与折叠式资产浏览器**：
   - `AssetArtifacts.json`、`.meta` 与完整消费链（`AssetReimportCapabilities.cs`、`AssetArtifactManifest.cs`、`AssetIdentityIndex.cs`、`EditorAssetReimporter.cs`、`Tools/asset_artifact_manifest.py`、`Tools/cascaded_project.py`、`Tools/check_assets.py`）向后兼容升级为 `(sourcePath, subAssetKey)` 复合主键（单产物 `.png`/`.obj` 的 `subAssetKey == ""` 完全兼容既有格式）；源 `.meta` 持久维护 `subAssets: { subAssetKey -> AssetGuid }` 与 `importSettings`（连同 `.gltf` 外部 `.bin`/贴图文件依赖与 `targetSkeletonGuid` 依赖哈希共同纳入增量失效判断），多产物源将受管二进制子产物（`.mesh`/`.skel`/`.anim`/`.tex`）收拢至受管只读目录并支持移动/重命名/整源删除与重导剪辑差集 `I2` 安全清理；同步补齐 `AssetRef.cs` / `ReferenceFields.cs` 对 `.mesh`/`.skel`/`.anim` 二进制资产的加载与引用校验分支；
   - 资产浏览器（`EditorService`、`AssetDisplay.cs`、`EditorProtocol.cs` + `EditorWeb/src/{assets,protocol}.ts`）保持 `list-assets` `{ path, kind }` 向后兼容，默认将多产物源折叠为单张主卡片（如 `Hero.glb ▸ 5`，无源稀疏工程同样按 `sourcePath` 聚合），支持一键展开子资产卡片、直接拖放至 SceneView/Hierarchy/Inspector `ReferenceFields`、搜索直达子资产、Inspector 区分源 Import Settings 与子资产只读预览，以及右键 **「提取独立副本（Extract）」**（落位受管目录之外，永不参与后续差集清理）；
   - `PKG-02` `Tools/export_standalone.py --prune-assets` BFS 引用闭包扩展识别 `.skel` / `.anim` / 蒙皮 `.mesh`，实现单条动画剪辑粒度精准裁剪且独立发布包零 `.gltf`/`.glb` 残留。

## Capabilities

### New Capabilities
- `gltf-model-and-skeletal-import`: 定义前后端分离的 `IModelFormatParser → ImportedSceneIR → ModelAssetCompiler` 导入契约、`1:N` 子资产 `.meta`/`AssetArtifacts.json` 稳定 GUID 与 `I2` 差集同步规则、折叠展开式资产浏览器与提取副本契约，以及 `.mesh(skin/RT-ready)`/`.skel`/`.anim` 确定性产物编解码。

### Modified Capabilities
- （无直接破坏既有主规范：所有 `ASSET-05`/`ASSET-06`/`PKG-02`/`list-assets` 扩展均保持 `subAssetKey == ""` 单产物完全向后兼容，且 `interface-ids.lock` / `binding-methods.lock` 零变更。）

## Impact

- **Affected Components**: `Scripting/AssetGenerator/AssetGenerator.cs`（`Schema.ReferenceTarget()` 识别 `Mesh`/`Skeleton`/`AnimationClip` 二进制引用目标）、`Scripting/Managed/Assets/`（`AssetArtifactManifest.cs`、`AssetMeta.cs`、`AssetIdentityIndex.cs`、`AssetTypeCapabilities.cs`、`AssetReimportCapabilities.cs`、`AssetRef.cs`、`AssetAuthoring.cs`、`Mesh.cs`、新增 `Skeleton.cs`/`AnimationClip.cs`/`Importers/ModelPipeline/`、`GltfFormatParser.cs`、`ObjFormatParser.cs`、`ModelAssetCompiler.cs`）、`Scripting/Managed/Editor/`（`EditorAssetReimporter.cs`、`EditorService.cs`、`AssetDisplay.cs`、`EditorProtocol.cs`、`ReferenceFields.cs`）、`EditorWeb/src/{assets,protocol}.ts`、`Tools/{asset_artifact_manifest,cascaded_project,export_standalone,check_assets}.py`、`Test/GameInputTests/`。
- **Binding & ABI Impact**: **0 changes** to `Tools/CodeGen/interface-ids.lock` & `Tools/CodeGen/binding-methods.lock`。
- **Risk**: 中——涉及 `ASSET-06` 清单模型扩展与资产浏览器 UI 折叠分组，需严格以全量 `AssetArtifactCacheTests`、`AssetAutoReimportTests`、`check_external_project.py`（7f）与 `check_standalone_player.py` 验证零回归。
