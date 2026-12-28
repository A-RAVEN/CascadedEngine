## Context

目前 CascadedEngine 的 `CAResources/` 内容根同时存放两类文件：
1. **引擎自有结构化文本资产**：`.scene`（`SceneCodec`，兼作顶层关卡与可复用子场景集合）与 `[GameAsset]`（`GeneratedAssetCodec` 生成的 `.mat`/`.config` 等）；
2. **外部原生源文件**：`.png`、`.obj`、`.slang`、`.cs` 等。

当前所有资源引用（`AssetRef<T>`、`MeshRenderer.MeshPath`/`ShaderPath`）仅保存相对路径字符串，导致在资产浏览器中重命名或跨目录移动资源后引用立刻失效。用户已明确拍板采用 **Godot 4 混合方案**，避免 Unity 全量 `.meta` 在大项目中的文件膨胀与空目录复活问题，同时彻底杜绝单文件中心索引的 Git 合并冲突。

## Goals / Non-Goals

**Goals:**
- 建立维度无关、Git 友好的混合资源身份系统（自有格式写头 `assetGuid`、仅外部原生资产写旁路 `.meta`、目录零 `.meta`）。
- 实现双向内存索引 `AssetIdentityIndex`，具备重复 GUID 冲突告警与孤儿 `.meta` 诊断。
- 实现双写引用 `{ "guid": "...", "path": "..." }` 与旧版纯路径字符串 100% 兼容，做到移动/改名后场景与 `[GameAsset]` 引用无缝解析，缺失引用可定位且保存无关字段时不破坏原引用。
- 在 `AssetDatabase` 与 `asset-authoring` 中提供受控 `move`（跨目录移动）及 `.meta` 联动（`rename`/`move`/`delete`/`duplicate`），并在资产浏览器隐藏 `.meta`。
- 提供只读 CI 静态校验工具 `Tools/check_assets.py`。

**Non-Goals:**
- 不为文件夹或 `.cs` 脚本生成 `.meta` 文件（`.cs` 按类型名/程序集解析）。
- 不把内存索引缓存提交到 Git（任何缓存仅驻内存或临时目录）。
- 不在本批实现导入参数编辑 UI（仅在 `.meta` 结构预留可扩展字段）。
- 不修改任何 C++ 原生接口（`IResource`、`IResourceFactory`、`CRenderBackend` 零改动）。

## Decisions

### D1. 混合身份存储规则（Godot 4 模型）
- **自有结构化文本资产**（`SceneCodec` 管理的 `.scene`、`GeneratedAssetCodec` 管理的 `[GameAsset]`）：
  - 在顶层 JSON 对象中新增可选字段 `"assetGuid": "<36字符小写uuid-d>"`（如 `"3b7d..."`）。
  - 新建自有资产（`CreateDeclared`、`builtin.scene` 等）默认写出新 `"assetGuid"`；读取旧版无 `"assetGuid"` 文件时保持 100% 兼容，不擅自修改磁盘文件（仅在保存或显式 `EnsureIdentity` 时写入）。
  - **严禁**为自有结构化资产额外生成 `.meta` 文件。
- **外部原生源资产**（内容根内非 `.cs`、非 `.meta`、非目录、非 `obj`/`bin` 产物、非自有结构化资产的常规文件，如 `.png`、`.obj`、`.slang`、`.wav`）：
  - 使用旁路文件 `<原文件名>.meta`（UTF-8 无 BOM，缩进可读 JSON）：
    ```json
    {
      "formatVersion": 1,
      "guid": "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx"
    }
    ```
  - 仅在“首次被建立引用 / 显式 `EnsureIdentity` / 通过编辑器创建外部资产（如 `builtin.shader`）”时按需落盘 `.meta`（**绝不在只读枚举 `list-assets` 中静默修改用户工程目录**！这样既保持纯只读枚举契约，也不破坏既有 `Samples/` 目录快照与零污染门禁）。
- **文件夹**：一律不生成 `.meta`。

### D2. `AssetIdentityIndex` 扫描、去重与冲突诊断
- `AssetIdentityIndex` 位于 `Scripting/Managed/Assets/AssetIdentityIndex.cs`（纯托管、线程安全快照、只读扫描，跳过 `obj`/`bin` 与 `ReparsePoint`）：
  - 读取所有自有 JSON 资产的顶层 `"assetGuid"` 与所有 `*.meta` 的 `"guid"`（仅当对应目标文件存在时计入有效映射；若目标文件不存在则记入 `OrphanMetas`）。
  - 若同一 `guid` 被多个相对路径声明，**不覆盖**，而是把该 `guid` 标记进 `DuplicateGuids`（记录全部冲突路径列表），且解析该 `guid` 时显式报错点名冲突双方，防止随机加载错误资产。
  - 若某 `.meta` JSON 损坏或 `guid` 非合法 UUID，记入 `MalformedMetas` 并跳过，不中断其余资产扫描。
- 扫描结果按内容根 + 版本快照缓存，在 `list-assets`、新建/重命名/移动/删除/刷新后即时失效重建。

### D3. 双写引用格式、回退解析与 `AssetGenerator` 兼容
- `AssetRef<T>` 扩展为同时承载 `Key`（相对路径，可空）与 `Guid`（可选稳定 UUID，小写 `D` 格式）：
  - `new AssetRef<T>(string key)` 保持原签名不变（`Guid = null`），100% 源码与二进制兼容；
  - 新增 `new AssetRef<T>(string key, string guid)` 与 `AssetRef<T>.FromJson(ref Utf8JsonReader)` / `WriteJson(Utf8JsonWriter)` 统一辅助。
- **序列化形状**：
  - 当 `Guid` 为空时，写出原字符串 `"Models/Gold.mat"`（既有单测与历史文件零变化）；
  - 当 `Guid` 非空时，写出双写对象 `{ "guid": "<uuid>", "path": "Models/Gold.mat" }`；
  - 反序列化同时接受 `JsonTokenType.String`（旧格式）与 `JsonTokenType.StartObject`（新格式 `guid` + `path`），非法键仍严格复用 `AssetDatabase.CheckReferenceKey` 拒绝越界/保留名。
- **`SceneCodec` 兼容**：
  - `MeshRenderer` 新增可选 `MeshGuid`、`ShaderGuid`（运行时可为空）；
  - 当实体不含任何 GUID/子场景实例扩展字段时，仍按原 v1–v4 语义读写；存在扩展字段时写出 `"meshGuid"` / `"shaderGuid"`（保持 `SceneCodec` 向后兼容读取全部 v1–v4 旧场景）。
- **解析优先级（`AssetDatabase.ResolveReference`）**：
  1. 若有 `Guid`：查 `AssetIdentityIndex`；若冲突 → 返回 `Conflict`（点名全部冲突路径）；若命中唯一现存路径 → 返回 `ResolvedByGuid(livePath)`（即使文件已改名或移动到其他子目录！）；
  2. 若无 `Guid` 或索引未命中：回退检查 `Key`（`path`）；若路径存在 → 返回 `ResolvedByPathFallback(key)`（可在保存时自动补回新 GUID）；
  3. 否则返回 `Missing(guid, lastKnownPath, reason)`——在 Inspector 显示原引用路径/GUID、具体原因及「清除 / 重新定位」动作，保存无关字段时原引用原样保留不丢失。

### D4. `RenameEntry` / `MoveEntry` / `DeleteEntry` / `DuplicateEntry` 的 `.meta` 原子联动
- `AssetDatabase.RenameEntry`、`DeleteEntry` 与新增 `MoveEntry(contentRoot, relativePath, targetDirectory)`：
  - 复用 `NormalizeRelativePath` / `NormalizeDirectory` / `AuthoringPath` / `EnsureNoReparsePointInSubtree`（变更前先对源/产物根及 `.meta` 全部预检）；
  - 文件操作时若存在旁路 `<file>.meta`（且非重解析点），与主文件同步移动/重命名/删除；
  - 目录操作时目录内所有文件连同旁路 `.meta` 随 `Directory.Move` / `Directory.Delete` 一起移动/删除，所有 GUID 100% 保留；
  - `MoveEntry` 禁止把目录移动到自身或其子目录下，禁止移入 `obj`/`bin`/`.shLib`，并受 `Play.Busy` 与 `IsProtectedOpenScenePath` 保护；
  - `DuplicateEntry` 复制文件时，若是自有结构化资产则重写副本 `"assetGuid"` 为新 UUID，若是外部资产且存在 `.meta` 则为副本生成含新 UUID 的 `.meta`，严禁产生 GUID 碰撞。

### D5. 资产浏览器协议纯加法与 `.meta` 隐藏
- `EditorService.EnumerateAssets` 跳过 `*.meta` 文件（不进入 `assets` 列表，不影响任何既有资产计数测试）。
- 按三处镜像顺序先改 `PROTOCOL.md`，再同步 `protocol.ts` 与 `EditorProtocol.cs`：
  - `asset-authoring` 新增 `action: "move"`（入参 `path`、`directory`，出参 `{ path: "<newRelPath>" }`），协议版本保持 `1`，命令集仍为 12 条、错误码仍为 12 条。

## Risks / Trade-offs

- **[Risk] 只读枚举若自动补写 `.meta` 会污染 `Samples/` 并在只读/CI 环境下失败** → **Mitigation**：严格禁止在 `list-assets` / 扫描期写盘；仅在写操作（创建、显式绑定引用、显式迁移、保存）时按需生成 `.meta` 或写入 `assetGuid`。
- **[Risk] `AssetGenerator` 生成代码改写 `AssetRef<T>` 序列化可能破坏既有 `ReferenceTests` / `TestEditorAgentControl`** → **Mitigation**：当 `Guid == null` 时继续输出纯字符串，反序列化同时兼容 `String` 与 `{ guid, path }` 对象，保证既有 JSON 读写测试逐项全绿。
- **[Risk] 外部资源管理器只移动主文件漏带 `.meta` 导致产生孤儿 `.meta` 与回退路径** → **Mitigation**：解析链自动回退 `path` 救回并给出诊断，同时提供 `Tools/check_assets.py` 检出孤儿 `.meta` 与重复 GUID。
