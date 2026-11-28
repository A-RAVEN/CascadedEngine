## MODIFIED Requirements

### Requirement: shader-library 提供者必须隐去 shLib 显示其实际编译源路径

MUST 有 `ShaderSourceDisplayProvider`（kind=shader-library）。**源映射 MUST 从 shLib 字节读**（PathHash 序列化即源路径串，`m_ShaderFiles` 键与 `ShaderFileInfo.path`）：主线程读 shLib 字节提取实际编译进库的源路径列表（相对 CAResources），映射源文件 `CAResources/<路径>.slang`，填进 AssetContext.SourceFiles；提供者 MUST 纯投影（不碰文件系统/不调门面），MUST NOT 产 shLib 自身条目，MUST 产每个源路径一条 AssetEntry（**仅 path+kind 两字段**：kind=shader-source，path=相对工程根；提供者全权浏览器忠实渲染，D5）。**缺源文件的历史路径**（真实库当前 0 条、夹具构造）MUST 仍产条目（kind=shader-source-missing），MUST NOT 静默跳过。两 shLib 产源条目 MUST 按 path 去重。**主线程读 shLib 字节（`EditorService.TryCollectShaderSourceFiles`，非提供者）MUST 用 `FileShare.ReadWrite`（照 `AssetDatabase.ReadAllBytes` 既有写法），容忍共享相容、已 flush 且不再写的持有句柄（IOManager 写批流缓存）；MUST NOT 用默认 `File.ReadAllBytes`（`FileShare.Read`）致与已有写句柄冲突报 `E_ASSET_ROOT`。独占持有者（不共享）仍 MUST 显式失败、MUST NOT 静默跳过被锁库。**

#### Scenario: shLib 隐去实际源路径显现

- **WHEN** 临时工程根预置写死源路径串的 shLib（CAAssets）+ 对应 .slang 源，注册提供者后 list-assets
- **THEN** 结果 MUST NOT 含 shLib 条目；MUST 含 shLib 字节里每个源路径对应的源条目，path（相对工程根）/kind=shader-source 逐条等于写死期望；源条目数 MUST 等于写死值（非「==源文件数」恒等式）；条目 MUST 仅 path+kind 两字段

#### Scenario: 缺源历史路径不静默跳过

- **WHEN** shLib 含一条无对应源文件的历史路径
- **THEN** MUST 产该条目（kind=shader-source-missing），MUST NOT 静默丢弃；调用方 MUST 能从条目看到略去了什么（源路径）

#### Scenario: 两 shLib 去重

- **WHEN** 临时根预置两个 shLib（Vulkan/D3D12）含重叠源路径
- **THEN** 源条目 MUST 按 path 去重无重复；缺源 kind MUST 保留

#### Scenario: shLib 被共享相容持锁时源映射仍可读

- **WHEN** 以写访问、共享读句柄（Win32 `CreateFileW` `GENERIC_WRITE`/`FILE_SHARE_READ`/`OPEN_EXISTING`，不截断）持锁**两个 shLib（Vulkan + D3D12）**期间发 list-assets
- **THEN** 源映射 MUST 仍读出源路径并产完整 7 条源条目、`Shaders/Shared.slang` MUST 仍在、shader-source-missing（无对应 .slang 的 Missing）MUST 仍在，MUST NOT 报 `E_ASSET_ROOT`；捕获异常后跳过被锁库致丢 shader-source-missing（条目数 6）的实现 MUST 不符合本场景