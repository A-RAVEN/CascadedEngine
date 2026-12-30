# Tasks — ASSET-05 (`declare-asset-identity-storage-per-type`)

## 1. 红态基线验证
- [ ] 1.1 确认当前 `AssetTypeCapabilities` 尚无 `AssetIdentityStorageMode` / `AssetIdentityPolicy` / `ResolveIdentityStorage`，且 `AssetDatabase.RenameEntry` 允许 `.png -> .cs` 跨策略改后缀、`Tools/check_assets.py` 不支持 `EditorProject.json` 的 `assetIdentityPolicies`。

## 2. 公开身份存储策略契约与单一解析入口
- [ ] 2.1 在 `Scripting/Managed/Assets/AssetTypeCapabilities.cs` 新增公开枚举 `AssetIdentityStorageMode`（`None`、`EmbeddedHeader`、`SidecarMeta`）与公开记录 `AssetIdentityPolicy`；扩展 `AssetCreatorDescriptor` 主构造追加第 9 个可选参数 `IdentityStorage = null`（保留 7 参构造重载，防 `CS0121` 命名参数二义性）。
- [ ] 2.2 在 `Scripting/Managed/Assets/GeneratedAssetCodec.cs` 新增轻量零分配 `HasRegisteredExtension(string normalizedExt)`；在 `AssetTypeCapabilities` 实现内置策略表（含 `.scene`/`.mat`/`.cue`/`.mix` 与离线表 1:1 对齐）、分层显式/创建器策略管理、`RegisterIdentityPolicy` / `UnregisterIdentityPolicy` / `IdentityPolicySnapshot`（Stage 隔离与原子 `ActivateStage`）、和带文件长度与 16 字节 peek 保护的 `ResolveIdentityStorage` / `ResolveTargetRoot`；并在 `Scripting/Managed/GameAssembly.cs` 的 `Load` 补齐 `AssetTypeCapabilities.Stage`/`ActivateStage` 与异常 `ClearForOwner`。
- [ ] 2.3 在 `Packages/RuntimeUI/UiAssetCreators.cs` 显式声明 `.rml` / `.rcss` 的 `IdentityStorage = AssetIdentityStorageMode.None`（`TargetRoot = AssetTargetRoot.RuntimeAssets`）。

## 3. 收敛 AssetMeta / AssetIdentityIndex 与跨策略改后缀守卫
- [ ] 3.1 重构 `Scripting/Managed/Assets/AssetMeta.cs` 的 `IsEngineStructuredAsset` 与 `CanHaveSidecarMeta` 委派至 `AssetTypeCapabilities.ResolveIdentityStorage`，消除硬编码后缀判断。
- [ ] 3.2 更新 `Scripting/Managed/Assets/AssetIdentityIndex.cs`（`Build`、`EnsureIdentity`、`EnsureAllIdentities`）按 `ResolveIdentityStorage` 三模式分发，对非 `SidecarMeta` 目标旁的违规 `.meta` 记入 `MalformedMetas` 且不采纳进 `GuidToPath`。
- [ ] 3.3 在 `Scripting/Managed/Assets/AssetAuthoring.cs` 的 `RenameEntry` 与 `DuplicateEntry` 新增改后缀守卫（未改后缀直接放行；`EmbeddedHeader` 禁止改后缀；其余禁止跨 `AssetIdentityStorageMode` 或跨 `AssetTargetRoot` 边界，放行如 `.jpeg -> .jpg` 同策略改后缀与 `.meta` 同步）。

## 4. 离线静态校验工具对齐
- [ ] 4.1 更新 `Tools/check_assets.py` 维护与内置表 1:1 一致的 `DEFAULT_IDENTITY_POLICIES`，支持解析 `EditorProject.json` 可选 `assetIdentityPolicies` 并严格校验合法枚举与非法组合（`E_INVALID_IDENTITY_POLICY`），让自定义 `targetRoot` 同步参与边界检查，并将 `E_DISALLOWED_META` 扩展至所有非 `SidecarMeta` 目标文件。
- [ ] 4.2 先修复并迁移 `Tools/test_check_assets.py` 至双根 `validate_project` 布局（修复既有 `ImportError`），再追加自定义 `assetIdentityPolicies`、`E_INVALID_IDENTITY_POLICY`、自定义边界违规与非 `SidecarMeta` 违规 `.meta` 测试用例。

## 5. 单元测试、双配置构建与全量回归
- [ ] 5.1 在 `Test/GameInputTests/Program.cs` 补充 `VerifyAssetIdentityPoliciesAndGuards` 覆盖内置策略、自定义策略注册与热重载清理、非法组合/冲突拒绝、违规 `.meta` 诊断及 `RenameEntry`/`DuplicateEntry` 跨策略改后缀守卫与同策略放行。
- [ ] 5.2 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`，确认零编译错误且 `CA_BIND` 绑定指纹零变动。
- [ ] 5.3 运行 `GameInputTests`、`CoreTests`（双配置）、`AudioPackageTests`、`RuntimeUiPackageTests`、`python -O -B Tools/test_check_assets.py`、`Tools/check_assets.py`（全仓示例）、`Tools/check_interface_encapsulation.py`（双配置 0 违规）、`python -O -B Tools/check_external_project.py`（双配置）、`python -O -B Tools/check_editor_launcher.py`（双配置静默）与 `python -O -B Tools/check_project_manager.py`（双配置静默）。
- [ ] 5.4 记录 `evidence/verification.md`，同步更新 `docs/ROADMAP.md` 与 `docs/testing.md`，归档合并规范并独立提交。
