# Tasks — ASSET-05 (`declare-asset-identity-storage-per-type`)

## 1. 红态基线验证
- [ ] 1.1 确认当前 `AssetTypeCapabilities` 尚无 `AssetIdentityStorageMode` / `AssetIdentityPolicy` / `ResolveIdentityStorage`，且 `AssetDatabase.RenameEntry` 允许 `.png -> .cs` 跨策略改后缀、`Tools/check_assets.py` 不支持 `EditorProject.json` 的 `assetIdentityPolicies`。

## 2. 公开身份存储策略契约与单一解析入口
- [ ] 2.1 在 `Scripting/Managed/Assets/AssetTypeCapabilities.cs` 新增公开枚举 `AssetIdentityStorageMode`（`None`、`EmbeddedHeader`、`SidecarMeta`）与公开记录 `AssetIdentityPolicy`；扩展 `AssetCreatorDescriptor` 增加可选 `IdentityStorage` 属性并保留旧构造重载。
- [ ] 2.2 在 `AssetTypeCapabilities` 实现内置策略表、动态 `[GameAsset]` 扩展名联动、`RegisterIdentityPolicy` / `UnregisterIdentityPolicy` / `IdentityPolicySnapshot`（含非法组合与冲突覆盖校验、以及与 `Stage`/`ActivateStage`/`ClearForOwner` 同步的脚本热重载生命周期清理）和统一解析入口 `ResolveIdentityStorage` / `ResolveTargetRoot`。
- [ ] 2.3 在 `Packages/RuntimeUI/UiAssetCreators.cs` 显式声明 `.rml` / `.rcss` 的 `IdentityStorage = AssetIdentityStorageMode.None`（`TargetRoot = AssetTargetRoot.RuntimeAssets`）。

## 3. 收敛 AssetMeta / AssetIdentityIndex 与跨策略改后缀守卫
- [ ] 3.1 重构 `Scripting/Managed/Assets/AssetMeta.cs` 的 `IsEngineStructuredAsset` 与 `CanHaveSidecarMeta` 委派至 `AssetTypeCapabilities.ResolveIdentityStorage`，消除硬编码后缀判断。
- [ ] 3.2 更新 `Scripting/Managed/Assets/AssetIdentityIndex.cs`（`Build`、`EnsureIdentity`、`EnsureAllIdentities`）按 `ResolveIdentityStorage` 三模式分发，对非 `SidecarMeta` 目标旁的违规 `.meta` 记入 `MalformedMetas` 且不采纳进 `GuidToPath`。
- [ ] 3.3 在 `Scripting/Managed/Assets/AssetAuthoring.cs` 的 `RenameEntry` 与 `DuplicateEntry` 新增跨 `AssetIdentityStorageMode` / 跨 `AssetTargetRoot` 改后缀拦截守卫，保留同策略同归属改后缀（如 `.jpeg -> .jpg`）与 `.meta` 同步。

## 4. 离线静态校验工具对齐
- [ ] 4.1 更新 `Tools/check_assets.py` 维护与内置表 1:1 一致的 `DEFAULT_IDENTITY_POLICIES`，支持解析 `EditorProject.json` 可选 `assetIdentityPolicies` 并校验非法策略组合（`E_INVALID_IDENTITY_POLICY`），将 `E_DISALLOWED_META` 扩展至所有非 `SidecarMeta` 目标文件。
- [ ] 4.2 扩展 `Tools/test_check_assets.py` 覆盖自定义 `assetIdentityPolicies`、非法策略组合拦截、非 `SidecarMeta` 违规 `.meta` 拦截与无配置默认兜底。

## 5. 单元测试、双配置构建与全量回归
- [ ] 5.1 在 `Test/GameInputTests/Program.cs` 补充 `VerifyAssetIdentityPoliciesAndGuards` 覆盖内置策略、自定义策略注册与热重载清理、非法组合/冲突拒绝、违规 `.meta` 诊断及 `RenameEntry`/`DuplicateEntry` 跨策略改后缀守卫与同策略放行。
- [ ] 5.2 前台执行 `python build.py --config RelWithDebInfo` 与 `python build.py --config Debug`，确认零编译错误且 `CA_BIND` 绑定指纹零变动。
- [ ] 5.3 运行 `GameInputTests`、`CoreTests`（双配置）、`AudioPackageTests`、`RuntimeUiPackageTests`、`python -O -B Tools/test_check_assets.py`、`Tools/check_assets.py`（全仓示例）、`Tools/check_interface_encapsulation.py`（双配置 0 违规）、`python -O -B Tools/check_external_project.py`（双配置）、`python -O -B Tools/check_editor_launcher.py`（双配置静默）与 `python -O -B Tools/check_project_manager.py`（双配置静默）。
- [ ] 5.4 记录 `evidence/verification.md`，同步更新 `docs/ROADMAP.md` 与 `docs/testing.md`，归档合并规范并独立提交。
