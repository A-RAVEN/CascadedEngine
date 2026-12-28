## Context

目前编辑器已经具备两块资产基础设施：
- `Scripting/Managed/Editor/AssetDisplay.cs`（`IDisplayProvider` / `AssetDisplayProviders`）：负责资产的只读投影与按需详情（`asset-details`），保持核心 `IResource` 接口零编辑器逻辑。
- `Scripting/Managed/Assets/AssetAuthoring.cs`（`AssetDatabase.CreateDeclared`）：负责 `[GameAsset]` 声明数据资产的受控创建、路径越界/符号链接检查与原子失败回滚。

但在日常开发体验中，以下能力仍然缺失：
1. 无法通过统一机制在资产浏览器创建通用资源（文件夹、C# 脚本 `.cs`、空场景 `.scene`、着色器 `.slang`），也无法让可选包或工程通过统一契约注册自定义文件模板创建器。
2. `list-assets` 仅返回文件条目（由 `/` 派生目录），导致新建的空文件夹在界面上不可见。
3. 缺少受控的文件/目录重命名（`rename`）、安全删除（`delete`）与系统资源管理器定位（`reveal`）。

## Goals / Non-Goals

**Goals:**
- 在 `Scripting.Managed.Assets` 中定义维度无关、公开且易扩展的资源类型创建能力契约（`IAssetCreator`、`AssetCreatorDescriptor`、`AssetCreationContext`、`AssetTypeCapabilities`），不污染 C++ 核心 `IResource` / `IResourceFactory`。
- 将内置通用创建器（文件夹、`C#` 脚本、场景、着色器）、已有 `[GameAsset]` 声明类型以及第三方/包/工程注册的自定义创建器统一聚合进 `asset-authoring: catalog` 与 `create`，按 `source`（`builtin` / `declared` / `custom`）区分，既有 `[GameAsset]` 语义与版本过期保护 100% 兼容。
- 在 `list-assets` 结果中以纯加法暴露 `directories: string[]`（含空目录），不修改 `AssetEntry` 两字段（`path`+`kind`）极简契约。
- 为 `asset-authoring` 新增受控的 `rename`、`delete`、`reveal` 三个动作，复用 `AssetDatabase.AuthoringPath` 与 `CheckSegment` 路径安全边界，严守试玩只读与当前打开场景保护，且 `reveal` 在静默/headless 测试态下零弹窗。

**Non-Goals:**
- 不修改 `EditorWeb` 双栏布局、图标网格或右键菜单 UI（由 `ED-06` 承接；本 change 仅同步 `EditorWeb/src/protocol.ts` 并保持既有前端编译和行为完全兼容）。
- 不实现移动/重命名后跨 `.scene` 文件的自动引用重写（留待 `3D-08`）。
- 不新增或修改任何 C++ 接口及 CodeGen 绑定。

## Decisions

### D1. 资源类型创建能力契约与注册表（`AssetTypeCapabilities`）
- 新增公开抽象：
  ```csharp
  public sealed record AssetCreatorDescriptor(
      string TypeId,
      string Menu,
      string Category,
      string Icon,
      string Extension,       // 文件夹为 ""，其余以 "." 开头如 ".cs" / ".scene" / ".slang"
      string DefaultName,
      bool IsDirectory = false);

  public sealed record AssetCreationContext(
      string ContentRoot,
      string Directory,       // 内容根相对目录，根目录为 ""
      string LeafName,        // 经 CheckSegment 校验的无后缀名称
      string RelativePath);   // 最终内容根相对路径

  public interface IAssetCreator
  {
      AssetCreatorDescriptor Descriptor { get; }
      byte[] CreateContent(AssetCreationContext context); // IsDirectory==true 时返回空数组
  }
  ```
- 注册表 `AssetTypeCapabilities` 提供线程安全的 `Register(IAssetCreator)` / `Unregister(string typeId)` / `Snapshot()`，区分内置（`builtin`）与可选包/工程扩展（`custom`）：
  - 脚本热重载时（`GameAssembly.Reload`），扩展注册器按版本清理旧注册、避免卸载泄漏；内置创建器常驻。
  - 注册校验：`TypeId` 非空且全局唯一（不能与内置或已有 `custom`/`declared` 冲突），`Extension` 在 `!IsDirectory` 时须以 `.` 开头且不含非法字符，`Menu` / `DefaultName` 非空。

### D2. 四个内置通用创建器与 C# 脚本模板校验
1. **文件夹（`builtin.folder`）**：`Menu = "文件夹"`、`Category = "基础"`、`Icon = "folder"`、`Extension = ""`、`DefaultName = "NewFolder"`、`IsDirectory = true`。通过 `AuthoringPath` 校验后创建目录，冲突（已有同名文件或目录）则拒绝。
2. **C# 脚本（`builtin.csharp-script`）**：`Menu = "C# 脚本"`、`Category = "脚本"`、`Icon = "csharp"`、`Extension = ".cs"`、`DefaultName = "NewScript"`。
   - 对 `LeafName` 做严格 C# 标识符校验（首字符为字母或 `_`，其余为字母/数字/`_`，且避开常见 C# 关键字如 `class`/`namespace`/`static` 等），非法类名直接拒绝并返回可读错误，避免创建出破坏热编译的半成品 `.cs`。
   - 生成最小合法 C# 类模板（含清晰命名空间与类骨架，UTF-8 无 BOM）；写盘成功后，若编辑器脚本编译监视器处于开启状态，现有脚本轮询/重载链自动检测并触发增量编译。
3. **空场景（`builtin.scene`）**：`Menu = "场景"`、`Category = "场景"`、`Icon = "scene"`、`Extension = ".scene"`、`DefaultName = "NewScene"`。复用 `SceneCodec.Encode(Scene.Create(context.LeafName))` 生成与当前格式完全兼容的空场景文件。
4. **着色器（`builtin.shader`）**：`Menu = "着色器"`、`Category = "渲染"`、`Icon = "shader"`、`Extension = ".slang"`、`DefaultName = "NewShader"`。生成最小可解析 Slang 骨架模板（含清晰注释占位）。

### D3. 统一目录聚合与原子文件操作（`create` / `rename` / `delete` / `reveal`）
- **`catalog` 聚合**：合并 `builtin` + `declared`（来自 `GeneratedAssetCodec.MenuSnapshot()`，保留其既有 `generation` 版本号）+ `custom`（扩展注册器）。对 `[GameAsset]` 的创建仍校验 `generation` 与类型存在性并走原 `AssetDatabase.CreateDeclared` 路径，确保既有 `CreateMenuAsset.inc` / `GameInputTests` 行为与错误诊断零回归；对 `builtin` / `custom` 创建走统一 `AssetDatabase.CreateWithCreator(...)`，执行 `CheckSegment`、`AuthoringPath`（越界与 ReparsePoint/符号链接阻断）、父目录存在性、源文件与产物冲突检查及原子写入（临时文件 + 替换/失败清理）。
- **`rename` 安全规则**：
  - 参数 `{ action: "rename", path, newName }`；仅允许同目录内重命名（`newName` 经 `CheckSegment` 校验且不含 `/` 或 `\`）；
  - 文件重命名默认保留原扩展名（若 `newName` 已带同扩展名则去重，不允许静默改变为危险/非法后缀；若用户显式带合法新扩展名且非产物后缀，或保留原后缀策略按统一规则钉死：对带后缀文件若 `newName` 未含 `.` 则自动沿用原后缀）；
  - 拒绝重命名虚拟条目（`shader-module` / `source-omitted` / `.shLib` 虚拟库）、拒绝重命名当前打开的场景文件（`Document.Instance != null && path == Document.Key` 或其祖先目录）、拒绝试玩期操作、拒绝目标已存在。
- **`delete` 安全规则**：
  - 参数 `{ action: "delete", path }`；经 `AuthoringPath` 校验目标位于内容根内且非符号链接、非内容根本身；
  - 拒绝试玩期操作、拒绝删除虚拟条目、拒绝删除当前打开的场景文件（或其祖先目录）；
  - 删除源文件时若对应产物根存在同相对路径产物且非目录则一并清理；删除目录时仅在调用方明确传入路径为合法子目录时安全移除（含对目录内链接的递归前检测，防止经目录内 junction 删到外部文件！）。
- **`reveal` 安全规则**：
  - 参数 `{ action: "reveal", path }`；先经 `AuthoringPath` 确认文件或目录真实存在且位于内容根内；
  - 仅在非静默交互桌面下（无 `CASCADED_EDITOR_HEADLESS` / 无 `CASCADED_TEST_OFFSCREEN` / 无 `CASCADED_EDITOR_NO_REVEAL=1`）调用 `Process.Start("explorer.exe", $"/select,\"{absPath}\"")`；在静默/测试环境下返回 `{ ok: true, revealed: false, path: absPath }` 并记录读数，**绝对不弹系统资源管理器窗口**，确保静默门禁 0 可见窗！

### D4. 空目录枚举（`list-assets` 纯加法 `directories`）
- `EditorService` 在主线程扫描 `CAResources` 枚举源文件时，同步收集全部合法相对子目录路径（跳过 ReparsePoint 链接目录与隐藏临时目录），按序数排序放入 `list-assets` 结果的 `directories: string[]` 字段。
- 既有的 `assets` 数组、`asset_list_total` / `asset_list_visible` 读数与所有既有条目计数断言保持 100% 不变。

## Risks / Trade-offs

- **[Risk] 删除含 junction/符号链接的子目录时 `Directory.Delete(path, true)` 可能误删外部目标或触发异常** → **Mitigation**：删除目录前显式递归检查该子树内所有子目录的 `FileAttributes.ReparsePoint`，一旦发现符号链接/junction 立即拒绝删除并返回 `E_ASSET_AUTHORING`。
- **[Risk] 试玩期间或场景打开期间重命名/删除正在编辑的 `.scene` 导致后续保存写错路径或崩溃** → **Mitigation**：所有 `create` / `rename` / `delete` 在 `ImGuiEditorShell` 持 `Document` 锁检查 `Document.Play.Busy`，`rename`/`delete` 额外校验目标路径不等于当前 `Document.Key` 且不是 `Document.Key` 的父目录前缀。
- **[Risk] 扩展注册的 `IAssetCreator` 在工程脚本热重载后留下旧 AssemblyLoadContext 引用导致卸载泄漏** → **Mitigation**：`AssetTypeCapabilities` 记录注册来源程序集代次（`GameAssembly.Instance`），在 `GameAssembly` 切换/卸载时自动回收上一代自定义创建器。
