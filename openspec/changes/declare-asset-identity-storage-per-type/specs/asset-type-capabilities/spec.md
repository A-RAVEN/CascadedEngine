# asset-type-capabilities Specification (Delta)

## MODIFIED Requirements

### Requirement: 维度无关的可扩展资源类型创建契约

`Scripting.Managed` MUST 提供公开、维度无关的资源类型创建与身份策略契约（`IAssetCreator`、`AssetCreatorDescriptor`、`AssetCreationContext`、`AssetIdentityStorageMode`、`AssetIdentityPolicy` 与注册表 `AssetTypeCapabilities`），使引擎内置类型、可选包与工程代码能够通过同一公开接口声明菜单项、分类、图标标识、扩展名、默认文件名、目标根目录、身份存储模式与模板内容生成器，而无需修改核心 `IResource` / `IResourceFactory` 原生接口或向引擎硬编码业务/维度类型。注册表 MUST 拒绝空/重复 `TypeId`、非法扩展名与非法身份存储组合，并在工程脚本热重载时自动清理上一代程序集注册的自定义创建器与自定义身份策略。

#### Scenario: 通过公开契约注册自定义资源创建器并同步生效其身份策略
- **WHEN** 可选包或工程代码向 `AssetTypeCapabilities` 注册一个自定义 `IAssetCreator`（如 `custom.dialog` / `.dlg`，声明 `TargetRoot = RuntimeAssets`、`IdentityStorage = EmbeddedHeader`），随后经 `asset-authoring` 的 `catalog` 查询、调用 `create` 并查询 `ResolveIdentityStorage`
- **THEN** `catalog` MUST 包含该自定义条目（带声明的 `typeId`/`menu`/`category`/`icon`/`extension`/`defaultName`/`source="custom"`），`create` 写出模板字节，`ResolveIdentityStorage` 返回 `EmbeddedHeader`，且脚本卸载或注销后 `catalog` 与策略表均不再保留该条目

#### Scenario: 拒绝重复或非法创建器及非法身份策略注册
- **WHEN** 注册空 `TypeId`、与已有内置/扩展类型重名的 `TypeId`、不以 `.` 开头的非目录扩展名，或在 `RuntimeAssets` 上声明 `SidecarMeta` / 在 `SourceFiles` 上声明 `EmbeddedHeader`
- **THEN** 注册调用 MUST 抛出参数异常且保持现有注册表完整不被污染
