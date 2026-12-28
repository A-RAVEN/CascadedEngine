## 1. Godot 4 混合资源身份层与受控移动/副本重签（`Scripting.Managed.Assets`）

- [ ] 1.1 [US1] 新增 `Scripting/Managed/Assets/AssetIdentityIndex.cs` 与 `AssetMeta.cs`：
  - 定义混合存储策略：自有结构化资产（`.scene`、`[GameAsset]`）从顶层 JSON 读写 `"assetGuid"`（绝不生成 `.meta`）；外部原生源文件（排除目录、`.cs`、`.meta`、`obj`/`bin`）按需读写旁路 `<file>.meta`（`{ "formatVersion": 1, "guid": "<uuid-d>" }`）；
  - 实现只读扫描 `AssetIdentityIndex.Build(contentRoot)`（跳过 `obj`/`bin`/`ReparsePoint`，不写盘），产出双向 `guid ↔ path` 映射、`DuplicateGuids` 冲突表、`OrphanMetas` 与 `MalformedMetas` 诊断。
- [ ] 1.2 [US1] 扩展 `Scripting/Managed/Assets/AssetAuthoring.cs` 与 `AssetTypeCapabilities.cs`：
  - 新建自有资产（`CreateDeclared`、`builtin.scene`）自动写入 `"assetGuid"`；新建外部资产（`builtin.shader`）按需保留无多余目录 `.meta`；
  - `RenameEntry` / `DeleteEntry` 同步处理旁路 `.meta`（变更前预检双根与 `.meta` 重解析点）；
  - 新增 `MoveEntry(contentRoot, relativePath, targetDirectory)`（防目录自嵌/越界/重名/重解析点、联动 `.meta` 与产物根）与 `DuplicateEntry`（为副本强制生成新 GUID 避免碰撞）。

## 2. 双写引用、旧路径迁移与代码生成器适配（`AssetRef<T>` / `AssetGenerator` / `SceneCodec`）

- [ ] 2.1 [US2] 扩展 `Scripting/Managed/Assets/AssetRef.cs`、`GeneratedAssetCodec.cs` 与 `Scripting/AssetGenerator/`：
  - `AssetRef<T>` 新增可选 `Guid` 字段与 `ResolveReference`（`Guid` 优先 → 冲突报错 → `path` 回退恢复 → 缺失保留原引用并报显式诊断）；
  - 编解码器与源生成器同时支持读取旧版字符串 `"path"` 与新版双写 `{ "guid": "...", "path": "..." }`；`Guid == null` 时保持原字符串输出兼容全部既有测试。
- [ ] 2.2 [US2] 扩展 `Scripting/Managed/Scene/SceneCodec.cs` 与 `Scripting/Managed/Scene/Scene.cs`：
  - `Scene` 顶层支持可选 `AssetGuid`；`MeshRenderer` 支持可选 `MeshGuid`/`ShaderGuid`；
  - 完整保留 v1–v4 旧场景读取与既有无扩展字段场景的兼容输出，在加载/解析时支持通过 `AssetIdentityIndex` 按稳定 GUID 追踪改名与移动后的网格/着色器路径。

## 3. 编辑器服务、协议镜像、资产浏览器隐藏 `.meta` 与静态校验脚本

- [ ] 3.1 [US1] [US2] 按三处镜像顺序更新 `Scripting/Managed/Editor/PROTOCOL.md`、`EditorWeb/src/protocol.ts` 与 `Scripting/Managed/Editor/EditorProtocol.cs`：纯加法新增 `asset-authoring: move`；在 `EditorService.cs` 枚举中隐藏 `*.meta` 文件，并在 `ImGuiEditorShell.cs` 接入 `MoveAsset`（持 `Document` 锁执行 `Play.Busy` 与打开场景/父目录守卫）与 `ReferenceFields.cs` 绑定引用时自动确保目标稳定身份并显示缺失引用详细诊断；在 `EditorWeb/src/assets.ts` 右键菜单补齐「移动到目录…」非阻塞 DOM 交互。
- [ ] 3.2 [P] [US1] 新增 `Tools/check_assets.py` 与隔离自测 `Tools/test_check_assets.py`：只读扫描指定工程 `CAResources` 检测重复 GUID、孤儿 `.meta`、损坏 `.meta` 及断链双写引用，支持 `--project` 参数。

## 4. 单元测试、双门禁回归与全量构建

- [ ] 4.1 [US1] [US2] 在 `Test/GameInputTests/` 新增 `AssetIdentityTests.cs` 并接入 `Program.cs`：覆盖混合身份存储（零目录/自有 `.meta`）、`RenameEntry`/`MoveEntry` 后引用持续解析、外部漏带 `.meta` 路径回退恢复、重复 GUID 冲突拦截、孤儿 `.meta` 检出、`DuplicateEntry` 新 GUID 防撞、非法移动（自嵌/越界/链接）拦截，以及旧版 v1–v4 场景与字符串引用完全兼容。
- [ ] 4.2 运行全量双配置构建（`RelWithDebInfo --render-fixtures`、`Debug --render-fixtures`、`Samples/PhysicsSandbox3D/build.py`），跑通 `CoreTests`、`GameInputTests`、`Tools/test_check_assets.py`、`check_interface_encapsulation.py`、`run_gpu_regression.py`、12/12 `GPUBackendTester --headless 1` 及双配置静默门禁 `check_editor_launcher.py`，在 `evidence/verification.md` 记录完整实测证据。
