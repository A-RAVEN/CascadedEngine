# ASSET-05 (`declare-asset-identity-storage-per-type`) 验收记录

- **日期**：2026-12-30
- **起点基线**：`fed0ccdf`（`main`，预审修订后）
- **测试配置**：Windows x64，`RelWithDebInfo` & `Debug` 双配置普通构建（`CA_WITH_TRACY=OFF`、`CA_SHADER_LIFETIME_PROBES=OFF`），Vulkan & D3D12 双后端。

## 1. 红态基线记录

- `AssetTypeCapabilities` 尚无 `AssetIdentityStorageMode` / `AssetIdentityPolicy` / `ResolveIdentityStorage`；身份判定硬编码在 `AssetMeta.cs` 且 `RenameEntry`/`DuplicateEntry` 不拦截跨身份策略改后缀。
- `python -O -B Tools/test_check_assets.py` → `ImportError: cannot import name 'validate_content_root' from 'check_assets'`（`rc=1`）。

## 2. 验收矩阵与结果

| 套件 | 配置 / 范围 | 结果 |
| --- | --- | --- |
| `python build.py --config RelWithDebInfo` & `Debug` | 双配置普通构建 | **PASS**（0 错误，53 接口 / 597 物理槽绑定指纹零变动） |
| `Test/GameInputTests`（含 `AssetIdentityTests` & `VerifyAssetIdentityPoliciesAndGuards`） | net8.0 | **PASS**（内置表 1:1 对齐、6/7/8/9 参 `AssetCreatorDescriptor` 零 `CS0121`、非法组合/覆盖内置拒绝、共享扩展名多创建器注销安全、热重载 `Stage`/`ActivateStage`/`ClearForOwner` 隔离、违规 `.meta` 记 `MalformedMetas` 且不入索引、`RenameEntry`/`DuplicateEntry` 跨策略及 `EmbeddedHeader` 改后缀拦截、`.jpeg -> .jpg` 同策略改后缀放行与 `.meta` 同步） |
| `Test/Audio/AudioPackageTests` & `Test/RuntimeUI/RuntimeUiPackageTests` | net8.0 | **PASS**（含 `UiAssetCreators` 显式声明 `IdentityStorage=None`） |
| `CoreTests.exe` | RelWithDebInfo & Debug | **PASS** |
| `python -O -B Tools/check_interface_encapsulation.py` | RelWithDebInfo & Debug | **PASS**（0 违规） |
| `python -O -B Tools/test_check_assets.py` | 离线校验隔离单测 | **PASS**（已迁移双根 `validate_project` 并覆盖 `DEFAULT_IDENTITY_POLICIES`、`assetIdentityPolicies`、边界校验、`E_DISALLOWED_META` 与 `E_INVALID_IDENTITY_POLICY`） |
| `python -O -B Tools/check_assets.py` | `PhysicsSandbox3D`, `Mesh3D`, `TwoPass2D` | **PASS**（0 错） |
| `python -O -B Tools/check_external_project.py` | RelWithDebInfo & Debug | **PASS**（双配置 10/10，含多包与中文路径/场景/临时目录及只读 SDK 0 写入） |
| `python -O -B Tools/check_editor_launcher.py` & `Tools/check_project_manager.py`（静默） | RelWithDebInfo & Debug | **PASS** |
