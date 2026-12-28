## 1. 维度无关的资源类型能力契约与内置创建器（`Scripting.Managed.Assets`）

- [x] 1.1 [US1] 新增 `Scripting/Managed/Assets/AssetTypeCapabilities.cs`：定义公开 `AssetCreatorDescriptor`、`AssetCreationContext`、`IAssetCreator` 及线程安全注册表 `AssetTypeCapabilities`（含 `Register`/`Unregister`/`Snapshot`、非法/冲突校验、以及随 `GameAssembly` 换代清理上一代自定义创建器）。
- [x] 1.2 [US1] 实现四个内置通用创建器（`builtin.folder`、`builtin.csharp-script` 含合法 C# 类名校验与最小可编译骨架、`builtin.scene` 复用 `SceneCodec`、`builtin.shader` 最小 `.slang` 骨架），并在 `AssetAuthoring.cs` 新增 `CreateWithCreator`、`RenameEntry`、`DeleteEntry` 与 `ResolveRevealPath`（复用 `AuthoringPath`/`CheckSegment`，含目录子树 ReparsePoint 递归检查与产物同步清理）。

## 2. 协议三处镜像与编辑器服务接入（`PROTOCOL.md` / `EditorProtocol.cs` / `EditorService.cs` / `protocol.ts`）

- [x] 2.1 [US2] 按「唯一事实源优先」顺序更新 `Scripting/Managed/Editor/PROTOCOL.md`，随后逐字镜像至 `EditorWeb/src/protocol.ts` 与 `Scripting/Managed/Editor/EditorProtocol.cs`：
  - `list-assets` 结果新增纯加法 `directories: string[]` 字段（保留 `AssetEntry` 的 `path`+`kind` 两字段不变）；
  - `asset-authoring` 新增 `rename`、`delete`、`reveal` 动作及统一 `AssetMenuItem` 字段（`source`、`defaultName`、`isDirectory`）。
- [x] 2.2 [US1] [US2] 在 `Scripting/Managed/Editor/EditorService.cs` 与 `ImGuiEditorShell.cs` 接入：
  - `EnumerateAssets` 收集内容根全部合法相对子目录（含空目录）写入 `list-assets` 响应的 `directories`；
  - `asset-authoring: catalog` 合并 `builtin` + `declared`（保留既有 `generation`）+ `custom`；
  - `asset-authoring: create/rename/delete/reveal` 路由至 `ImGuiEditorShell`（持 `Document` 锁执行试玩只读守卫、打开场景及其父目录保护、创建 `.cs` 后触发脚本热重载检测、以及 `reveal` 的静默环境零弹窗守卫）。

## 3. 单元测试、回归验证与全量构建

- [x] 3.1 [P] [US1] [US2] 在 `Test/GameInputTests` 新增覆盖 `AssetTypeCapabilities`（自定义注册/注销/冲突拒绝）、4 个内置创建器（含非法 C# 类名拒绝、空场景 `SceneCodec.Decode` 往返）、`RenameEntry`/`DeleteEntry`（越界/保留名/重名/符号链接/非空含链接目录拒绝）的确定性单测。
- [x] 3.2 [US2] 验证 `TestEditorAssetBrowser`、`TestCefWebPanel`、`TestEditorAgentControl --headless 1`（双后端）全部零回归，并在静默门禁下验证 `reveal` 不产生可见窗口。
- [x] 3.3 运行全量编译验证与修复：执行 `build.bat`（或 `python -B build.py --config RelWithDebInfo --render-fixtures`、`python -B build.py --config Debug --render-fixtures` 与 `python -B Samples/PhysicsSandbox3D/build.py`），若失败则分析并修复直到 `BUILD SUCCESSFUL`，并跑通 `CoreTests`、`GameInputTests`、`check_interface_encapsulation.py`、`run_gpu_regression.py` 及静默门禁 `check_editor_launcher.py`，在 `evidence/verification.md` 记录完整实测结果。
