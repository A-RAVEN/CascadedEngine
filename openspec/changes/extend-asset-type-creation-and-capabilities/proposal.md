## Why

完成 `ED-03`（Unity 风格菜单/工具栏/场景生命周期）与 `ED-04`（内嵌停靠 `Game` 视口）后，编辑器已具备基础编辑与试玩闭环，但资产类型系统与创作入口仍存在两处明显断层：其一，`IDisplayProvider` 只负责只读展示与详情，`AssetDatabase.CreateDeclared` 只覆盖 `[GameAsset]` 声明类型，无法在资源浏览器中右键新建文件夹、C# 脚本（`.cs` 模板）、场景（`.scene`）或着色器（`.slang`），也缺乏可供可选包/工程扩展的统一资源创建契约；其二，资产列表 `list-assets` 不返回空目录，新建空文件夹无法展示，且缺少受控的重命名、删除与在系统资源管理器定位命令。需要在引擎侧补齐维度无关的资源类型能力扩展与安全文件操作契约，为 `ED-06` Unity 风格双栏资源浏览器提供稳定底座。

## What Changes

- **统一资源类型创建与能力扩展契约（C# 引擎侧 `Scripting.Managed.Assets` / `Scripting.Managed.Editor`）**：
  - 新增公开、维度无关的资源类型能力契约（`IAssetCreator` / `AssetCreationContext` / `AssetCreatorDescriptor` 与注册表 `AssetTypeCapabilities`），允许引擎内置类型、可选包（`Packages/*`）与工程脚本（`Samples/*`）通过同一接口声明菜单路径、分类、图标标识、扩展名、默认文件名与模板内容生成器，零硬编码业务/维度类型。
  - 将既有 `[GameAsset]` 声明类型（`GeneratedAssetCodec.MenuSnapshot()`）无缝桥接进同一统一目录（`catalog`），既有 `CreateDeclared` 行为、版本校验与回滚保证 100% 保留。
  - 新增四个引擎通用内置创建器：
    1. **文件夹（`builtin.folder`）**：在目标目录下创建合法子目录；
    2. **C# 脚本（`builtin.csharp-script`）**：按合法 C# 标识符清洗类名并生成可直接编译的最小脚本模板（支持 `OnStart`/`OnUpdate` 或基础类型骨架），落盘后自动触发既有 `EditorService` 脚本热重载监视链；
    3. **空场景（`builtin.scene`）**：复用 `SceneCodec` 生成合法空 `.scene` 文件（可立即在浏览器双击打开）；
    4. **着色器模板（`builtin.shader`）**：生成合法最小 `.slang` 模板文件。
- **受控文件/目录管理与空目录枚举（协议 v1 纯加法扩展）**：
  - 在 `Scripting/Managed/Editor/PROTOCOL.md`、`EditorWeb/src/protocol.ts`、`Scripting/Managed/Editor/EditorProtocol.cs` 三处逐字同步协议加法：
    - `list-assets` 返回结果在保留 `assets: AssetEntry[]`（`path`+`kind` 极简两字段零改动）的基础上，新增可选加法字段 `directories: string[]`（返回内容根下全部相对子目录路径，包含空目录）。
    - `asset-authoring` 在保留既有 `catalog` / `create` / `select` / `drag` 四个 `action` 的基础上，新增 `rename`（同目录安全重命名文件或目录）、`delete`（安全删除内容根下源文件或空/非空子目录并清理对应产物登记）、`reveal`（在非静默交互桌面下于系统资源管理器中定位选中条目；静默/headless 测试态安全记录不弹窗）。
  - 全部写操作严格复用 `AssetDatabase.AuthoringPath` 与 `CheckSegment` 越界/符号链接/保留名/重名守卫，试玩期（`Play.Busy`）一律拒绝写操作，且禁止删除或重命名当前处于打开/脏状态的场景文件（或虚拟 `shader-module`/`source-omitted` 条目）。

## Non-goals

- 不在本 change 中重构 `EditorWeb` 的双栏视觉样式、网格/列表视图切换与右键菜单 UI（由紧接的 `ED-06` `redesign-unity-style-asset-browser` 承接）。
- 不实现移动/改名后的跨场景 GUID 引用自动修复（留待 `3D-08` `track-stable-asset-references`）。
- 不在浏览器内提供文本代码编辑器，也不修改 C++ 核心 `IResource` / `IResourceFactory` 反向绑定接口。

## Capabilities

### New Capabilities
- `asset-type-capabilities`: 定义维度无关、可扩展的资源类型创建与能力注册契约（`IAssetCreator` / `AssetTypeCapabilities`）、内置通用创建器（文件夹、C# 脚本、场景、着色器）、与 `[GameAsset]` 的统一目录聚合，以及受控重命名/删除/定位与安全守卫语义。

### Modified Capabilities
- `editor-asset-browser`: 放宽原只读约束中「仅允许创建 `[GameAsset]`」的限制，允许在宿主显式启用 `assetAuthoring` 能力时通过 `asset-authoring` 执行统一资源创建、新建文件夹、受控重命名/删除与定位；在 `list-assets` 结果中加法暴露 `directories` 以支持空目录展示；同步 `PROTOCOL.md` / `protocol.ts` / `EditorProtocol.cs` 三处镜像。
- `game-asset-authoring`: 将 `[GameAsset]` 声明类型桥接至统一的 `asset-authoring` 目录（带 `source` 区分 `builtin` / `declared` / `custom`），保留既有版本过期拒绝、重名/越界保护与部分失败回滚语义。

## Impact

- **托管核心与编辑器服务**：`Scripting/Managed/Assets/`（新增 `AssetTypeCapabilities.cs` 与内置创建器，扩展 `AssetAuthoring.cs` 的安全重命名/删除方法）、`Scripting/Managed/Editor/{EditorProtocol.cs,EditorService.cs,ImGuiEditorShell.cs,PROTOCOL.md}`。
- **前端协议镜像**：`EditorWeb/src/protocol.ts`（同步新类型字段与 action，保持既有 `assets.ts` 编译通过与回归零破坏）。
- **C++ 与绑定面**：零 C++ 原生接口与 CodeGen 绑定改动（`check_bindings.py`、`check_bindable_audit.py`、`check_interface_encapsulation.py` 0 违规）。
- **测试**：`Test/GameInputTests` 新增覆盖全部内置/自定义创建器、C# 标识符校验、重命名/删除越界与打开场景保护的单测；`Test/GPUBackendTester` 回归验证既有 `TestEditorAssetBrowser`、`TestCefWebPanel`、`TestEditorAgentControl` 双后端全绿。
