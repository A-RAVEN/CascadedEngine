## Why

在 `ED-05` 与 `ED-06` 为资产浏览器补齐了创建、重命名与目录组织能力之后，场景和 `[GameAsset]` 内的资源引用仍然只记录裸相对路径（例如 `Models/Gold.mat`、`Shaders/SandboxLit.slang`）。一旦在编辑器内重命名或跨目录移动被引用资源，所有引用该资源的场景与数据资产都会立刻断链；同时，缺失引用和误复制引起的重复身份缺乏系统级诊断，大项目协作也面临路径脆弱与 Git Diff 可读性两难的问题。

按用户确认的 **Godot 4 混合资源身份方案**（自有结构化文本资产把 `assetGuid` 写入文件头、仅外部原生源文件配轻量旁路 `.meta`、目录零 `.meta`、引用双写 `guid` + 可读 `path` 并支持路径回退与旧路径平滑迁移），可以兼顾稳定身份、Git 友好协作、目录整洁与人类可读 Diff，并为 `3D-09`（统一 `.scene` 子场景实例化与嵌套复用）奠定可靠底座。

## What Changes

- **Godot 4 混合资源身份层（`Scripting.Managed.Assets`）**：
  - 引擎自有结构化资产（`.scene`、`[GameAsset]` 声明资产）在顶层 JSON 文件头直接携带 `"assetGuid": "<uuid-d>"`，**不生成 `.meta` 文件**；
  - 外部原生源文件（`.png`、`.obj`、`.slang` 等，排除 `.cs`、`.meta`、文件夹及 `obj`/`bin`）使用轻量旁路 `<file>.meta`（`{ "formatVersion": 1, "guid": "<uuid-d>" }`），预留导入设置扩展位；**文件夹严禁生成 `.meta`**；
  - 新增内存级、不入库的 `AssetIdentityIndex`：扫描 `CAResources` 建立双向 `guid ↔ relativePath` 索引，支持冲突检测（重复 GUID 显式点名两个冲突文件，绝不静默覆盖）与孤儿 `.meta` 检测；
  - 扩展 `AssetDatabase.RenameEntry` / `DeleteEntry` 并新增 `MoveEntry`（跨目录移动文件或目录）：原子联动旁路 `.meta` 与产物根，保持 GUID 不变并遵循既有路径越界/符号链接/`Play.Busy`/打开场景守卫；新增 `DuplicateEntry` 时对副本强制签发新 GUID，防止复制撞车。
- **双写引用格式与旧路径平滑迁移（`AssetRef<T>` / `GeneratedAssetCodec` / `SceneCodec` / `AssetGenerator`）**：
  - `AssetRef<T>` 保持 `Key`（可读相对路径）兼容并新增可选 `Guid` 字段；
  - JSON 编解码同时兼容旧版裸字符串（`"Models/Gold.mat"`）与新版双写对象（`{ "guid": "...", "path": "Models/Gold.mat" }`）；`SceneCodec` 对 `MeshRenderer` 的 `meshPath`/`shaderPath` 同步支持可选 `meshGuid`/`shaderGuid`（无扩展字段时旧 v1–v4 场景读取与写入行为零破坏）；
  - 解析顺序严格遵循：**① 按 GUID 精确解析（改名/跨目录移动不断链）→ ② GUID 冲突显式报错 → ③ GUID 缺失或未命中时按 `path` 回退恢复并记诊断 → ④ 双双缺失时保留原引用并输出显式缺失诊断（点名 `guid`、最后已知 `path` 与原因，绝不静默丢弃或置空）**。
- **编辑器、资产浏览器与静态校验集成**：
  - `EditorService.EnumerateAssets` 自动隐藏 `.meta` 文件，不污染资产树与计数；
  - 协议三处镜像（`PROTOCOL.md` / `protocol.ts` / `EditorProtocol.cs`）纯加法新增 `asset-authoring: move` 动作（参数 `path`、`directory`），并在资产浏览器右键菜单/交互与 Inspector 缺失引用定位中暴露；
  - 新增轻量只读静态校验脚本 `Tools/check_assets.py`（含自测 `Tools/test_check_assets.py`）：快速扫描 `CAResources` 检查重复 GUID、孤儿 `.meta`、损坏 `.meta` JSON 与断链引用。

## Capabilities

### New Capabilities
- `stable-asset-references`: 定义 Godot 4 混合资源身份存储规则（自有头内嵌 + 外部旁路 `.meta` + 零目录 `.meta`）、`AssetIdentityIndex` 冲突/孤儿诊断、双写 `{ guid, path }` 引用解析与旧路径迁移，以及跨目录安全移动与静态校验工具契约。

### Modified Capabilities
- `typed-asset-references`: 扩展 `AssetRef<T>` 支持双写 `{ guid, path }` 持久化与 GUID 优先解析，改名/跨目录移动后不断链，同时完全兼容旧版纯路径字符串。
- `editor-asset-browser`: 在枚举阶段过滤隐藏 `.meta` 旁路文件，并在协议三处镜像与 `asset-authoring` 中纯加法支持受控 `move` 动作。

## Impact

- **受影响代码**：`Scripting/Managed/Assets/`（新增 `AssetIdentityIndex.cs`、`AssetMeta.cs`，扩展 `AssetRef.cs`、`AssetAuthoring.cs`、`GeneratedAssetCodec.cs`）、`Scripting/AssetGenerator/`（双写 `AssetRef<T>` 读写代码生成）、`Scripting/Managed/Scene/SceneCodec.cs`、`Scripting/Managed/Editor/`（`PROTOCOL.md`、`EditorProtocol.cs`、`AssetAuthoring.cs`、`EditorService.cs`、`ImGuiEditorShell.cs`、`ReferenceFields.cs`）、`EditorWeb/src/protocol.ts`、`EditorWeb/src/assets.ts`、`Tools/check_assets.py`、`Test/GameInputTests/`。
- **架构与封装**：**零 C++ 原生接口与绑定改动**（`IResource`/`IResourceFactory` 不动），完全维度无关（2D/3D 通用），不污染核心渲染与物理模块；既有 v1–v4 场景与既有 12/12 编辑器 GPU 套件零回归。
