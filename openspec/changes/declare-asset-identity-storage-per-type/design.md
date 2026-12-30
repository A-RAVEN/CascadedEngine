## Context

在 `3D-08`（`stable-asset-references`）与 `ASSET-05a`（`source-and-runtime-asset-separation`）落地后，引擎确立了两大目录与身份原则：
1. `CAResources/` 只存纯源文件（外部素材可按需带旁路 `<file>.meta`），`CAAssets/` 只存引擎直接读取的运行时资产（自有结构化 JSON 内嵌顶层 `assetGuid`，严禁放 `.meta`）；
2. `AssetTypeCapabilities` 已作为 `Scripting.Managed.Assets` 的公开扩展入口，支持内置类型、可选包（如 `Packages/RuntimeUI/UiAssetCreators.cs`）与用户工程注册 `IAssetCreator`（含脚本热重载期 `Stage`/`ActivateStage`/`ClearForOwner` 隔离）。

然而当前身份存储规则仍散落硬编码在 `AssetMeta.cs`（`IsEngineStructuredAsset`、`CanHaveSidecarMeta`）、`AssetIdentityIndex.cs` 与 `Tools/check_assets.py` 中：
- 无法由可选包或工程为自定义后缀声明“该类型是 `EmbeddedHeader` / `SidecarMeta` 还是 `None`”；
- `RenameEntry` / `DuplicateEntry` 未阻止改后缀导致身份存储策略切换（如 `.png` 改成 `.cs` 会残留孤儿 `.meta`，或 `.scene` 改成 `.png` 会丢失文件头身份语义）；
- `AssetIdentityIndex.Build` 对非 `SidecarMeta` 文件旁的 `.meta`（除 `.cs` 外，例如 `.rml.meta`、`.scene.meta`）缺乏统一的策略级诊断。

## Goals / Non-Goals

### Goals
1. 将“某扩展名是否分配 GUID、采用文件头内嵌还是旁路 `.meta`、归属 `CAResources` 还是 `CAAssets`”收敛为单一公开契约 `AssetIdentityStorageMode` + `AssetIdentityPolicy`，由 `AssetTypeCapabilities` 统一承载与解析。
2. 允许内置类型、`[GameAsset]`、可选包与工程代码通过同一公开接口声明策略，并复用既有脚本热重载 `Stage`/`ActivateStage`/`ClearForOwner` 生命周期，杜绝卸载残留。
3. 在 `AssetDatabase.RenameEntry` / `DuplicateEntry` 实施跨身份策略/跨目录归属改后缀硬拦截。
4. 保持 `Tools/check_assets.py` 离线静态校验与内置默认表 1:1 对齐，并支持工程在 `EditorProject.json` 可选声明自定义后缀策略，实现无程序集离线核验。
5. 零 C++ 公共头/原生接口/绑定指纹改动，零破坏现有工程与单测。

### Non-Goals
- 不实现文件监听、自动重导入或运行时热重载（`ASSET-07`）。
- 不实现远程 DDC 或无源缓存拉取（`ASSET-06`）。
- 不变更 `.scene`（v5）、`[GameAsset]` 或 `.meta`（`formatVersion: 1`）磁盘编码格式。

## Decisions

### D1. 公开身份存储策略契约（`Scripting/Managed/Assets/AssetTypeCapabilities.cs`）
新增公开枚举与描述符：
```csharp
public enum AssetIdentityStorageMode
{
    /// <summary>不分配资产 GUID（目录、.cs 源码、.meta、机器导入/编译产物 .shLib/.aud/.tex/.mesh 及非身份运行时文件）。</summary>
    None = 0,
    /// <summary>引擎自有结构化文本资产，在顶层 JSON 文件头内嵌 "assetGuid"，严禁生成旁路 .meta。</summary>
    EmbeddedHeader = 1,
    /// <summary>外部原生源文件，通过同目录旁路 &lt;file&gt;.meta 存储稳定 GUID（仅允许位于 SourceFiles 根）。</summary>
    SidecarMeta = 2,
}

public sealed record AssetIdentityPolicy(
    string Extension,
    AssetIdentityStorageMode Storage,
    AssetTargetRoot TargetRoot,
    string DisplayName = null);
```
并扩展 `AssetCreatorDescriptor` 增加可选 `AssetIdentityStorageMode? IdentityStorage = null`（保留旧 7 参/8 参构造重载，源码 100% 兼容）：
- 当 `IdentityStorage` 为 `null` 且 `!IsDirectory` 时，按确定性默认映射：`TargetRoot == AssetTargetRoot.SourceFiles` 时，`.cs` 为 `None`，其余为 `SidecarMeta`；`TargetRoot == AssetTargetRoot.RuntimeAssets` 时，`.scene` 为 `EmbeddedHeader`，其余为 `None`（如 `.rml`/`.rcss`）。
- 当调用 `AssetTypeCapabilities.Register(IAssetCreator)` 注册非目录创建器时，同步把其解析出的 `AssetIdentityPolicy` 登记到策略表（同 `OwnerInstance`，热重载时随创建器一并切换/清理）。
- 非创建型扩展名（如 `.png`/`.obj`/`.wav`/`.aud`/`.tex`/`.mesh`）通过 `AssetTypeCapabilities.RegisterIdentityPolicy(AssetIdentityPolicy policy)` 显式注册，遵守严格校验：
  1. `Extension` 必须以 `.` 开头、长度 ≥ 2、不含路径分隔符或非法文件名字符，且不得为 `.meta`；规范化为小写存储；
  2. **合法组合约束**：`SidecarMeta` 只能配 `AssetTargetRoot.SourceFiles`（禁止在 `CAAssets/` 生成旁路 `.meta`）；`EmbeddedHeader` 只能配 `AssetTargetRoot.RuntimeAssets`（禁止在 `CAResources/` 放置引擎自有结构化运行时资产）；违反组合一律抛 `ArgumentException`；
  3. **冲突保护**：同一扩展名若以**相同 `(Storage, TargetRoot)`** 重复注册视为幂等，若以**不同策略**覆盖内置或已有活动策略则抛 `ArgumentException`（防止包间静默互踩）。

### D2. 内置策略表与单一解析入口 `ResolveIdentityStorage`
`AssetTypeCapabilities` 内置表（与 `ASSET-05a` 严格一致）：
- `EmbeddedHeader` + `RuntimeAssets`：`.scene`；另动态查询 `GeneratedAssetCodec.MenuSnapshot()` / 已注册 `[GameAsset]` 扩展名（`.mat`、`.cue`、`.mix` 及工程自定义 `[GameAsset]`）视为 `EmbeddedHeader` + `RuntimeAssets`。
- `SidecarMeta` + `SourceFiles`：`.png`、`.jpg`、`.jpeg`、`.tga`、`.bmp`、`.obj`、`.fbx`、`.gltf`、`.glb`、`.slang`、`.hslang`、`.wav`、`.ogg`、`.mp3`、`.flac`。
- `None` + `SourceFiles`：`.cs`。
- `None` + `RuntimeAssets`：`.rml`、`.rcss`、`.shlib`、`.aud`、`.tex`、`.mesh`、`.res`、`.ttf`、`.ttc`、`.otf`。

统一解析入口：
```csharp
public static AssetIdentityStorageMode ResolveIdentityStorage(
    string relativePath,
    string fullPath = null,
    AssetTargetRoot? rootHint = null)
```
解析优先级（完全确定性）：
1. 空路径、受限段（`obj`/`bin`/`.shLib`）、`.meta` 文件或已存在目录 → `None`。
2. 查显式注册表（内置策略 → 活动自定义策略 → 已登记 `[GameAsset]` 扩展名）命中即返回对应 `Storage`。
   - **特例兼容**：对未知或未登记的 `.json` 文件（或尚未加载游戏程序集时的 `[GameAsset]` 文件），若 `fullPath` 存在且文件头命中 `AssetMeta.HasGeneratedAssetEnvelope(bytes)`（`{type, version, data}`），返回 `EmbeddedHeader`。
3. 仍未命中的**未知扩展名兜底**：
   - 若 `rootHint == AssetTargetRoot.RuntimeAssets`（已知在 `CAAssets/` 下）→ `None`（绝不在 `CAAssets/` 擅自生成 `.meta`）；
   - 否则（在 `CAResources/` 或未分根的单根旧测试目录）→ `SidecarMeta`（与既有 `3D-08` 对任意外部素材支持 `.meta` 保持兼容）。

同时提供 `ResolveTargetRoot(string relativePath, string fullPath = null)` 供 `EditorService` / `AssetAuthoring` / 守卫复用。

### D3. `AssetMeta` 与 `AssetIdentityIndex` 收敛
- `AssetMeta.IsEngineStructuredAsset(relativePath, fullPath)` 改为：`AssetTypeCapabilities.ResolveIdentityStorage(relativePath, fullPath) == AssetIdentityStorageMode.EmbeddedHeader`。
- `AssetMeta.CanHaveSidecarMeta(relativePath, fullPath)` 改为：`AssetTypeCapabilities.ResolveIdentityStorage(relativePath, fullPath) == AssetIdentityStorageMode.SidecarMeta`。
- `AssetIdentityIndex.Build(contentRoot)` 增加可选 `AssetTargetRoot? rootHint = null`（默认 `null`，自动识别目录名 `CAAssets` → `RuntimeAssets`、`CAResources` → `SourceFiles`）：
  - 扫描 `.meta` 时，除检查目标是否存在外，显式调用 `ResolveIdentityStorage(exactTarget, targetFull, rootHint)`：若目标模式不是 `SidecarMeta`，记入 `MalformedMetas`（点名 `"该资源类型不允许旁路 .meta"`），绝不将其采纳进 `GuidToPath`；
  - 扫描普通文件读取顶层 `assetGuid` 时，仅当 `ResolveIdentityStorage(rel, full, rootHint) == EmbeddedHeader` 时才读取头 GUID（避免对任意普通 JSON 配置误报）。
- `AssetIdentityIndex.EnsureIdentity` 与 `EnsureAllIdentities` 按 `ResolveIdentityStorage` 三分支执行：`None` 明确拒绝（`EnsureIdentity` 抛 `InvalidOperationException`，`EnsureAllIdentities` 跳过）；`EmbeddedHeader` 写顶层 JSON `assetGuid`；`SidecarMeta` 写旁路 `.meta`。

### D4. 跨身份存储策略改后缀守卫（`AssetDatabase.RenameEntry` / `DuplicateEntry`）
在 `RenameEntry` 与 `DuplicateEntry` 算出 `oldKey` 和 `newKey` 后、落盘前：
- 计算 `oldMode = AssetTypeCapabilities.ResolveIdentityStorage(oldKey, source)` 与 `newMode = AssetTypeCapabilities.ResolveIdentityStorage(newKey, fullPath: null, rootHint)`（对自定义/已知扩展名按扩展名解析；若旧文件靠信封嗅探为 `EmbeddedHeader` 且新后缀不是同类结构化后缀，同样识别为变化）；
- 计算 `oldRoot` 与 `newRoot`（若两后缀在策略表中均有显式 `TargetRoot` 且不同）；
- 若 `oldMode != newMode` 或跨 `TargetRoot` 边界：直接抛 `ArgumentException` 并点名原后缀、目标后缀及各自策略，磁盘文件与 `.meta` 保持原样不变。
- 若仅同策略改后缀（如 `.jpeg` → `.jpg`，同属 `SidecarMeta` + `SourceFiles`），仍允许且 `.meta` 随文件同步改名或重签。

### D5. 离线静态校验工具对齐（`Tools/check_assets.py`）
- 将 `Tools/check_assets.py` 拆出与 `AssetTypeCapabilities` 内置表 1:1 对应的默认映射 `DEFAULT_IDENTITY_POLICIES`（`extension -> (storage_mode, target_root)`）。
- 支持读取 `<project>/EditorProject.json` 可选字段 `"assetIdentityPolicies"`（格式 `[{"extension": ".dlg", "storage": "embeddedHeader", "targetRoot": "assets"}]`），在无游戏程序集离线扫描时即可识别工程自定义扩展名；若声明非法组合（如 `sidecarMeta` + `assets`）立即报 `E_INVALID_IDENTITY_POLICY` 并返回非零退出码。
- 对 `CAResources/` 内任何策略为 `None` 或 `EmbeddedHeader` 的文件若旁挂 `.meta`（不再局限于 `.cs`），统一报 `E_DISALLOWED_META`；对 `CAAssets/` 内任何 `.meta` 继续报 `E_BOUNDARY_ASSETS_HAS_META`。

## Risks / Trade-offs

- **风险 1（旧测试单根目录无 `CAResources`/`CAAssets` 目录名）**：既有 `3D-08` 单元测试在临时单根目录同时放置 `.scene`、`.mat`、`.png` 与 `.dat`。
  - **缓解**：`ResolveIdentityStorage` 仅在明确传入 `rootHint` 或目录末段精确为 `CAAssets` 时把未知后缀判为 `None`；单根模式下已知运行时后缀仍按内置表精确识别，未知后缀保持 `SidecarMeta`，与 `3D-08` 全部测试 100% 兼容。
- **风险 2（`EditorProject.json` 新增可选 `assetIdentityPolicies` 被 C++ `StrictJsonParser` 拒收）**：
  - **核查**：`Editor/Main.cpp` 的 `LoadProjectManifest` 对未知顶层键走 `parser.SkipValue()`（支持任意嵌套对象/数组，深度上限 32），天然兼容 `assetIdentityPolicies` 而不报错；同时 `PROJ-01` 负向用例（重复键、`\u0000`、越界 `defaultScene`/`gameAssembly`）不受影响。

## Verification Plan

1. **红态基线**：实施前验证 `AssetIdentityStorageMode` 不存在、`AssetDatabase.RenameEntry` 允许将 `.png` 改为 `.cs` 且残留孤儿 `.meta`、`Tools/check_assets.py` 未拦截自定义策略非法声明。
2. **单元测试（`Test/GameInputTests`）**：
   - 验证内置策略表覆盖全部核心后缀与 `[GameAsset]` 动态联动；
   - 验证自定义 `RegisterIdentityPolicy` 与 `IAssetCreator` 注册、热重载 `Stage`/`ActivateStage`/`ClearForOwner` 清理、非法组合（`SidecarMeta + RuntimeAssets`、`EmbeddedHeader + SourceFiles`）与冲突覆盖拒绝；
   - 验证 `AssetIdentityIndex.Build` / `EnsureIdentity` / `EnsureAllIdentities` 按三模式正确分发并拦截非 `SidecarMeta` 目标旁的违规 `.meta`；
   - 验证 `RenameEntry` / `DuplicateEntry` 拦截 `.png -> .cs`、`.scene -> .png`、`.mat -> .txt` 等跨策略改后缀且保护原文件与 `.meta` 完好，同时允许同策略改后缀（`.jpeg -> .jpg`）。
3. **离线校验测试（`Tools/test_check_assets.py` + `Tools/check_assets.py`）**：
   - 验证 `DEFAULT_IDENTITY_POLICIES`、`EditorProject.json` 自定义 `assetIdentityPolicies`、非法策略拒绝、非 `SidecarMeta` 违规 `.meta` 拦截，以及全仓示例与外部模板工程 `0 errors`。
4. **双配置构建与全量回归**：`RelWithDebInfo` & `Debug` 构建通过、`check_interface_encapsulation.py` 双配置 0 违规、`CoreTests`、`AudioPackageTests`、`RuntimeUiPackageTests`、`check_external_project.py`（双配置）、`check_editor_launcher.py`（静默）与 `check_project_manager.py`（静默）全绿。
