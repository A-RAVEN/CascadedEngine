# asset-type-capabilities Specification

## Purpose

定义维度无关的公开资源类型创建与资产管理能力契约（`IAssetCreator`、`AssetTypeCapabilities`）、引擎内置通用资源创建器，以及受控重命名、删除与系统资源管理器定位的安全边界。

## Requirements

### Requirement: 维度无关的可扩展资源类型创建契约

`Scripting.Managed` MUST 提供公开、维度无关的资源类型创建与身份策略契约（`IAssetCreator`、`AssetCreatorDescriptor`、`AssetCreationContext`、`AssetIdentityStorageMode`、`AssetIdentityPolicy` 与注册表 `AssetTypeCapabilities`），使引擎内置类型、可选包与工程代码能够通过同一公开接口声明菜单项、分类、图标标识、扩展名、默认文件名、目标根目录、身份存储模式与模板内容生成器，而无需修改核心 `IResource` / `IResourceFactory` 原生接口或向引擎硬编码业务/维度类型。注册表 MUST 拒绝空/重复 `TypeId`、非法扩展名与非法身份存储组合，并在工程脚本热重载时自动清理上一代程序集注册的自定义创建器与自定义身份策略。

#### Scenario: 通过公开契约注册自定义资源创建器并同步生效其身份策略

- **WHEN** 可选包或工程代码向 `AssetTypeCapabilities` 注册一个自定义 `IAssetCreator`（如 `custom.dialog` / `.dlg`，声明 `TargetRoot = RuntimeAssets`、`IdentityStorage = EmbeddedHeader`），随后经 `asset-authoring` 的 `catalog` 查询、调用 `create` 并查询 `ResolveIdentityStorage`
- **THEN** `catalog` MUST 包含该自定义条目（带声明的 `typeId`/`menu`/`category`/`icon`/`extension`/`defaultName`/`source="custom"`），`create` 写出模板字节，`ResolveIdentityStorage` 返回 `EmbeddedHeader`，且脚本卸载或注销后 `catalog` 与策略表均不再保留该条目

#### Scenario: 拒绝重复或非法创建器及非法身份策略注册

- **WHEN** 注册空 `TypeId`、与已有内置/扩展类型重名的 `TypeId`、不以 `.` 开头的非目录扩展名，或在 `RuntimeAssets` 上声明 `SidecarMeta` / 在 `SourceFiles` 上声明 `EmbeddedHeader`
- **THEN** 注册调用 MUST 抛出参数异常且保持现有注册表完整不被污染

### Requirement: 引擎内置通用资源创建器与模板校验

引擎 MUST 默认提供四类维度无关的内置资源创建器并接入统一 `asset-authoring` 目录：`builtin.folder`（文件夹）、`builtin.csharp-script`（C# 脚本 `.cs`）、`builtin.scene`（空场景 `.scene`）与 `builtin.shader`（着色器 `.slang`）。其中新建 C# 脚本 MUST 校验类名为合法 C# 标识符并生成最小可编译类骨架；新建场景 MUST 复用 `SceneCodec` 生成合法空场景文件；新建文件夹与文件均 MUST 复用内容根路径安全校验（拒绝越界、保留设备名、符号链接与重名覆盖）。

#### Scenario: 新建文件夹、C# 脚本、场景与着色器

- **WHEN** 宿主启用 `assetAuthoring` 后，依次通过 `asset-authoring: create` 创建子目录 `Gameplay`、在 `Gameplay` 下创建 C# 脚本 `PlayerMarker`、空场景 `Stage2` 与着色器 `Tint`
- **THEN** 内容根下 MUST 分别生成 `Gameplay/`、`Gameplay/PlayerMarker.cs`（含合法 `class PlayerMarker` 定义）、`Gameplay/Stage2.scene`（可被 `SceneCodec.Decode` 正常解析）与 `Gameplay/Tint.slang`；`list-assets` 的 `directories` MUST 包含 `Gameplay`，且再次同名创建全部被拒绝返回 `E_ASSET_AUTHORING`

#### Scenario: 非法 C# 脚本类名被明确拒绝

- **WHEN** 通过 `builtin.csharp-script` 传入非法类名（如 `123Bad`、`class`、`a-b` 或 `../Evil`）
- **THEN** 请求 MUST 返回 `E_ASSET_AUTHORING` 并给出明确原因，不在磁盘写出任何文件

### Requirement: 受控资产重命名、删除与系统资源管理器定位

当宿主启用 `assetAuthoring` 能力时，`asset-authoring` 命令 MUST 支持受控的 `rename`、`delete` 与 `reveal` 动作，并严格执行以下安全守卫：试玩期间（`Play.Busy`）一律拒绝 `create`/`rename`/`delete`；路径越界、含符号链接/junction（含待删目录子树内的链接）、虚拟条目（`shader-module`/`source-omitted`）与重名冲突一律拒绝返回 `E_ASSET_AUTHORING`；禁止重命名或删除当前编辑器已打开的场景文件或其父目录；`reveal` 在静默/headless 测试模式下 MUST 严禁拉起外部可见窗口。

#### Scenario: 同目录安全重命名与删除源文件及空目录

- **WHEN** 在内容根下新建目录 `TempDir` 及文件 `TempDir/Sample.slang`，依次执行 `rename`（改为 `Renamed.slang`）与 `delete`（删除文件再删除空目录）
- **THEN** 重命名后原路径消失、新路径保留原内容且 `list-assets` 同步更新；删除后文件与目录均从磁盘与枚举结果移除

#### Scenario: 试玩期、打开场景与越界/链接目标被安全拦截

- **WHEN** 在试玩进行中发起 `create`/`rename`/`delete`，或尝试重命名/删除当前已打开的 `Scenes/Sandbox.scene`（或其父目录 `Scenes`），或传入 `../escape`、不存在路径与指向目录外 junction 的路径
- **THEN** 所有违规操作 MUST 返回 `E_ASSET_AUTHORING`，目标文件、目录与当前编辑文档保持完好无损

#### Scenario: 静默环境下定位操作不产生可见弹窗

- **WHEN** 在静默/headless 测试环境下对有效资产路径调用 `asset-authoring: reveal`
- **THEN** 服务端校验路径有效后返回 `ok: true` 且 `revealed: false`，MUST NOT 启动外部 `explorer.exe` 弹窗干扰静默门禁
