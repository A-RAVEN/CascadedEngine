# Design: Decoupled Model/Animation Import Pipeline, glTF 2.0 Frontend & 1:N Sub-Asset Model (`ANIM-01`)

## Context

- `Scripting/Managed/Assets/` 当前通过 `ISourceAssetReimporter` 按扩展名路由 `.png` → `.tex`、`.obj` → `.mesh`，并在 `AssetArtifactManifest`（`AssetArtifacts.json`）中假定 `sourcePath` 全局唯一（`1:1` 源到产物）。
- 当引入 `.gltf` / `.glb`（以及未来 `.fbx` / `.usd`）时，面临四个现实工程问题：
  1. 同一源格式既可能是纯静态模型、也可能是骨骼蒙皮角色、也可能是纯动作包（无网格）；
  2. 一份源文件需要稳定产出多份机器导入运行时资产（`.mesh`、`.skel`、多条 `.anim`、`.tex`），且重导后各子资产 GUID 必须稳定，同时绝不违反 `ASSET-06` 对原生用户资产（`.scene`/`.mat`）的受管清单禁令；
  3. 未来扩展 `.fbx` 等新格式时，绝不能把坐标系转换、权重归一化、骨架拓扑排序/重映射、子资产 GUID 管理与二进制写出逻辑再抄一遍；
  4. 资产浏览器不能把一个角色 `.glb` 展开成满屏几十个零散产物，同时又要允许用户方便地拖放单条 `.anim` 或 `.skel`。

## Goals / Non-Goals

- **Goals**:
  1. 落地 **三层前后端分离架构**（`IModelFormatParser` → `ImportedSceneIR` → `ModelAssetCompiler`），让 `.obj`、`.gltf`/`.glb` 与未来 `.fbx` 共享唯一一份输出编译后端与运行时编解码器。
  2. 向后兼容地将 `ASSET-06` 从 `1:1` 升级为 `1:N` 子资产模型（`(sourcePath, subAssetKey)` 复合键 + `.meta` `subAssets` GUID 映射 + `importSettings` 纳入 `importHash` + `I2` 精准差集清理 + 跨文件 `targetSkeletonGuid` 依赖追踪）。
  3. 定义统一向后兼容的 `.mesh`（可选蒙皮流 + 光追友好分离 `Position-Only` 布局元数据 + Submesh 标志）、`.skel`（拓扑序 `CASK`）与 `.anim`（SoA `CAAN`）确定性二进制格式。
  4. 升级资产浏览器支持多产物源默认折叠卡片、一键展开子资产直接拖放、搜索直达子资产、Inspector 源配置/子资产只读预览与右键「提取独立副本（Extract）」。
- **Non-Goals**:
  - 不在本 change 实现运行时动画播放/GPU 蒙皮渲染器（归属紧随其后的 `ANIM-02` `Packages/Animation`）。
  - 不引入 Assimp / FBX SDK 等重型 C++ 第三方依赖，不修改任何 C++ `CA_BIND()` 绑定面或锁文件。
  - 不在本 change 实现硬件光追 BLAS 构建（仅在 `.mesh` 产物中统一预留光追友好的分离位置流与 Submesh `Opaque/AlphaTest/DoubleSided` 标志）。

## Decisions

### D1. 前后端分离三层管线：`IModelFormatParser → ImportedSceneIR → ModelAssetCompiler`
- **前端契约（`IModelFormatParser`）**：
  - `string FormatId { get; }`（如 `"obj"`、`"gltf"`，未来 `"fbx"`）
  - `IReadOnlyList<string> Extensions { get; }`（如 `[".obj"]`、`[".gltf", ".glb"]`）
  - `ImportedSceneIR Parse(string sourceFullPath, CancellationToken ct)`
  - 强红线：前端实现 **MUST NOT** 访问 `CAAssets/`、**MUST NOT** 读写 `.meta` 或 `AssetArtifacts.json`、**MUST NOT** 序列化 `CAMH`/`CASK`/`CAAN`。
- **统一中间表示（`ImportedSceneIR`）**：
  - `SourceCoordinateSystem`（手性、Up 轴、单位缩放）、`IReadOnlyList<string> ExternalDependencies`（记录 `.gltf` 实际读取的外部 `.bin` 与外部贴图相对路径，供增量缓存失效与文件监视路由使用）、`IReadOnlyList<ImportedNode>`、`IReadOnlyList<ImportedMesh>`（顶点位置/法线/切线/UV、可选每顶点 4 骨骼 `Joints`/`Weights`、Submesh 范围与 `SubmeshSurfaceFlags`：`Opaque | AlphaTest | DoubleSided`）、`IReadOnlyList<ImportedSkin>`、`IReadOnlyList<ImportedAnimationClip>`（按节点/关节名与索引记录 `T/R/S` 通道及 `Step`/`Linear`/`CubicSpline`）、`IReadOnlyList<ImportedMaterial>`、`IReadOnlyList<ImportedTexture>`。
- **统一编译后端（`ModelAssetCompiler`）**：
  - 注册为通用多产物导入器，承接所有已注册 `IModelFormatParser` 扩展名；
  - 消费 `ImportedSceneIR` + `ModelImportSettings`（从源 `.meta` 读取）：
    - `importMeshes`（默认 `true`）、`importSkeleton`（默认 `true`）、`importAnimations`（默认 `true`）、`importTextures`（默认 `true`）、`importAsStatic`（默认 `false`，置 `true` 时烘焙绑定姿态为纯静态 `.mesh`）、`targetSkeletonGuid`（可选，把动画轨道按关节名重映射到既有外部 `.skel`）、`scaleFactor`（默认 `1.0`）；
  - 统一处理：坐标系转换与缩放、非单位权重归一化与 4 骨骼截断、骨骼父子拓扑排序（保证 `parentIndex < jointIndex`，拒绝环与非法父索引）、`targetSkeletonGuid` 关节名匹配与覆盖率诊断、按确定性规则生成全部机器导入二进制子产物（`.mesh`/`.skel`/`.anim`/`.tex`）并原子写盘；
  - **严格守住 `ASSET-06` 原生资产所有权红线**：`BuiltinImportedProductExtensions`（与 `AssetTypeCapabilities` / `Tools/asset_artifact_manifest.py`）仅新增 `.skel` 与 `.anim`，**绝不放开 `ForbiddenArtifactExtensions` 对 `.scene`/`.mat` 的禁令**，不削弱 `AssetArtifactCacheTests`！导入源的层级节点/材质槽描述随模型只读元数据（如 `.mesh` 材质槽表与 `AssetArtifacts.json` 主模型描述元数据）供拖放直接实例化场景实体；用户需要独立可编辑 `.mat` 或 `.scene` 时，经右键「提取独立副本（Extract）」或保存场景显式在受管目录之外创建 `EmbeddedHeader` 原生用户资产（绝不登记进 `AssetArtifacts.json`，永不被重导覆盖）；
  - **静态/骨骼/纯动画零分裂**：无 `Skins` 且无 `Animations` 的 `.glb`（或 `importAsStatic = true`）仅产出纯静态 `.mesh`（与 `.obj` 产出完全同构、零蒙皮字节、不依赖 `Packages/Animation`）；有 `Skins` 时产出蒙皮 `.mesh` + `.skel` + 可选 `.anim`/`.tex`；纯动作 `.glb`（`importMeshes=false, importSkeleton=false, targetSkeletonGuid=...`）仅产出 `.anim`。

### D2. 纯 C# 零依赖 glTF 2.0 / `.glb` 前端（`GltfFormatParser`）
- 依据 Khronos glTF 2.0 规范实现轻量确定性解析器：
  - 支持 `.glb`（验证 magic `0x46546C67`、version `2`、JSON chunk `0x4E4F534A` + BIN chunk `0x004E4942`）与 `.gltf`（外部 `.bin`/贴图严格校验相对路径不得逃逸工程源根 + `data:...;base64,...` 内嵌数据），并把所有实际读取到的外部 `.bin`/贴图路径收集进 `ImportedSceneIR.ExternalDependencies`；
  - 完整解析 `accessors` / `bufferViews`（含 `byteStride`、`componentType` `u8/u16/u32/f32`、normalized integer、`sparse` 校验）、`meshes`（`POSITION`/`NORMAL`/`TANGENT`/`TEXCOORD_0`/`JOINTS_0`/`WEIGHTS_0`）、`skins`（`joints`、`skeleton`、`inverseBindMatrices`）、`animations`（`channels` + `samplers` 含 `STEP`/`LINEAR`/`CUBICSPLINE`）、`materials`（`alphaMode` → `Opaque`/`AlphaTest`/`Blend`、`doubleSided`、`pbrMetallicRoughness`）、`images`（PNG/JPEG 字节或路径）；
  - 恶意/损坏文件（截断 chunk、越界 accessor、非法 URI 路径穿越、空节点环）必须抛出点名诊断的 `AssetFormatException` 且不污染旧产物。

### D3. 统一确定性二进制运行时格式（`CAMH` 扩展、`CASK`、`CAAN`）
- **`.mesh`（`CAMH` 向后兼容升级）**：
  - 现有静态 `CAMH` 头部与读取路径 100% 兼容（旧版文件零迁移成本）；
  - 新增可选特性标志与分块区：
    - `PositionStream`（紧凑 `float3[]`，面向光追 BLAS 与深度/阴影 Pass 零额外带宽读取）+ `AttributeStream`（法线/UV/切线）；
    - `SubmeshTable`（每 Submesh 起始索引、索引数、材质槽与 `SubmeshSurfaceFlags`：`Opaque`/`AlphaTest`/`DoubleSided`）；
    - 可选 `SkinStream`（仅蒙皮网格携带，每顶点 `ushort4 Joints + float4 Weights` = 24B，静态网格 0 字节）。
- **`.skel`（`CASK` v1 二进制）**：
  - 魔数 `CASK`、版本 1、关节数 `N`（拓扑序保证 `parent[i] < i`）、`ParentIndices[N]`、UTF-8 `JointNames[N]`、`BindLocalTRS[N]`、`InverseBindMatrices[N]`（按统一明确定义的 16 floats 存储，加载至 `System.Numerics.Matrix4x4` 时与 `SceneTransformMath.cs` 行向量约定 `Local * ParentWorld` 一致，由单测钉死）。
- **`.anim`（`CAAN` v1 二进制）**：
  - 魔数 `CAAN`、版本 1、`Duration`、`DefaultLoop`、可选 `TargetSkeletonGuid`、轨道数 `T`；每条轨道存储目标 `JointName` + 预绑定 `JointIndex` + 独立 SoA 的 `T`/`R`/`S` 关键帧时间戳与值数组及插值模式（`Step`/`Linear`/`CubicSpline`，其中 **`CubicSpline` 明确按 glTF 2.0 规范每关键帧紧凑存储 `(inTangent, value, outTangent)` 三元组**）+ 可选 `AnimationEvent[]`（时间 + 事件名）。
- **二进制资产 `AssetRef<T>`、组件生成器与 `ReferenceFields` 校验**：
  - 在 `Scripting/AssetGenerator/AssetGenerator.cs` 的 `Schema.ReferenceTarget()` 沿用现有 `Texture2D` 的内建识别方式新增 `Mesh`、`Skeleton`、`AnimationClip` 三个二进制资产目标类型（不改动 `Mesh` 禁止作为生成式 JSON 资产的既有规则，避免组件声明 `AssetRef<Mesh>` / `AssetRef<Skeleton>` / `AssetRef<AnimationClip>` 触发 `CASC001`）；
  - 在 `Scripting/Managed/Assets/AssetRef.cs` 与 `Scripting/Managed/Editor/ReferenceFields.cs` 中为 `.mesh` / `.skel` / `.anim` 二进制资产增加专用的校验与加载分支（核对魔数 `CAMH`/`CASK`/`CAAN` 与头部可读性），不再把二进制资产路由到期望 JSON 的 `GeneratedAssetCodec`。

### D4. `ASSET-06` `1:N` 子资产清单全链同步、`.meta` 稳定 GUID 与 `I2` 安全差集清理
- **全消费链同步升级清单**（避免局部升级导致加载或校验断裂）：
  1. `AssetReimportCapabilities.cs`：新增多产物导入结果返回集合（单产物旧接口保留兼容适配器）；
  2. `AssetArtifactManifest.cs` 与 `Tools/asset_artifact_manifest.py`：新增可选字段 `subAssetKey`（单产物 `.png`/`.obj` 省略或 `""`）、`productKind`、`role`（`"primary"`/`"sub"`）、`dependencyGuids`（如 `targetSkeletonGuid`）、`externalSourceHashes`（记录 `.gltf` 外部 `.bin`/贴图相对路径与哈希）与 `importSettingsHash`；唯一约束为 `productPath` 全局唯一、`assetGuid` 全局唯一、`(sourcePath, subAssetKey)` 复合键全局唯一；跨文件目标骨架依赖哈希通过 `dependencyGuids` 定位 `AssetArtifacts.json` 中目标骨架条目并取其 `productSha256` 纳入多产物扩展哈希（骨架拓扑变更而 GUID 不变时仍能稳定失效并重映射关联 `.anim`），C# 与 Python 在完整工程和无源稀疏工程中均依据同一套清单字段复算，且空键单产物保持原公式零变更；
  3. `AssetIdentityIndex.cs`：针对 `subAssetKey != ""` 的条目，按源 `.meta` 中的 `subAssets[subAssetKey]` 核验 GUID（而非与单一源顶层 GUID 比对）；
  4. `Tools/cascaded_project.py` 与 `Tools/check_assets.py`：清单修复/同步与检查逻辑严格保留各子资产独立 GUID，不再把同源多产物改写成同一个源 GUID；
  5. `EditorAssetReimporter.cs` 外部依赖监视：当外部 `.bin` 或外部贴图变更时，按清单中登记的 `externalSourceHashes` 反向定位并重导所属 `.gltf` 模型。
- **受管子产物物理落盘与两类 `I2` 安全清理**：
  - 单产物（`subAssetKey == ""`）保持现有路径规则零变化（如 `Models/Crate.obj` → `CAAssets/Models/Crate.mesh`）；
  - 多产物容器源（如 `Characters/Hero.glb`）在受管子目录（如 `CAAssets/Characters/.imported/Hero/`）下按确定性命名输出受管二进制子产物（`.mesh`/`.skel`/`.anim`/`.tex`），全部在 `AssetArtifacts.json` 中登记；`AssetAuthoring.cs` 对位于清单中的受管子产物**无论源文件是否存在**均施加后端写保护（禁止直接改名/覆盖/删除）；
  - 严格区分两种清理路径，并**一律保留既有产物哈希保护、非 Play 态清理边界与引用释放检查**：
    1. **已确认整源实时删除**：删除 `Hero.glb` 时一次性安全清理该 `sourcePath` 关联的全部受管子产物；
    2. **成功重导后子键消失（差集清理）**：同一 `sourcePath` 成功重导后，若旧清单中某 `(sourcePath, oldSubKey)` 不再出现在新产物集合中，校验哈希与引用释放后删除该孤儿子产物并移除清单条目；
  - **重命名恢复**：`EditorAssetReimporter.cs` 的重命名挂起表携带完整 `subAssets` 映射（而非单个 GUID），重命名 `Hero.glb` 为 `Knight.glb` 后全部子资产 GUID 保持不变。

### D5. 资产浏览器折叠分组、子资产拖放与 Extract 提取副本
- **`EditorService` `list-assets` 向后兼容扩展**：
  - 单产物源与手建资产保持原样；多产物源在目录视图下默认聚合为 1 条主条目（`path = "Characters/Hero.glb"`、`kind = "model"`），附带可选 `subAssets: [{ path, kind, subAssetKey, displayName, assetGuid, readOnly: true }]`；
  - 无源稀疏工程下根据 `AssetArtifacts.json` 的 `sourcePath` 同样聚合成同一张 `Hero.glb` 折叠卡片（标注 `productOnly: true`）。
- **前端交互（`EditorWeb/src/assets.ts`）**：
  - 卡片右上/右侧显示 `▸ N` 徽标，点击原地展开子资产小卡片；
  - 展开后的子资产均支持既有 `ED-10` 拖放票据（拖 `Hero.glb` 进场景实例化预制体，拖 `.anim`/`.skel`/`.mesh` 进 Inspector `ReferenceFields` 绑定 GUID）；
  - 搜索过滤与类型筛选同步匹配 `subAssets`，直接命中显示 `Hero.glb › Run (.anim)`；
  - 右键子资产禁止直接删/改名，提供 **「提取独立副本（Extract）」** 将子资产（或由模型材质槽生成的 `.mat`）复制到受管 `.imported/` 目录之外的 `CAAssets/` 路径，生成脱离源归属、永不参与后续差集清理的可自由编辑用户独立资产。

## Risks / Trade-offs

- **既有 `ASSET-06` 单产物路径与稀疏工程测试兼容性**：必须确保 `subAssetKey == ""` 时 `AssetArtifacts.json` 序列化、哈希计算、`check_assets.py` 与 `check_external_project.py [7f]` 100% 保持原语义零破坏。
- **跨文件骨架重映射与依赖环**：`Walk.glb` 依赖 `Hero.skel` 是一条有向单跳依赖（动作 → 骨架），`ModelAssetCompiler` 必须显式拒绝循环依赖，并在目标骨架尚未导入时先导入骨架或给出明确诊断。
