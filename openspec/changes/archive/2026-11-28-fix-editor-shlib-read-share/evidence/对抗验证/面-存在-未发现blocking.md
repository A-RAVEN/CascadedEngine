# 面-存在：未发现 blocking

结论：本面 **0 条 blocking**，**3 条 misleading**。三处都能靠改工件文字/改测试写法解决，不阻断修复与红态测试的可执行性。

## 一、已核通过的存在性项

| 检查项 | 结果 | 核对依据 |
|---|---|---|
| `EditorService.cs` 约 1459 是否 `File.ReadAllBytes(shaderLibraryFullPath)` | ✓ 真存在，逐字命中 1459 | `Scripting/Managed/Editor/EditorService.cs:1459: bytes = File.ReadAllBytes(shaderLibraryFullPath);` |
| `AssetDatabase.cs:64-72` 是否 `FileShare.ReadWrite` 读循环 | ✓ 真存在：64 行 `ReadAllBytes`、71-72 行 `FileStream(..., FileShare.ReadWrite)` | `AssetDatabase.cs:64` / `:72`；读循环 77-91 行 |
| `EditorService.cs:1994` 是否读 `.cs` 的 `File.ReadAllBytes` | ✗ 行号真、内容不对：1994 是 `ServeStatic` 的静态资源读取，不是 `.cs` 源 | 见 `主张-存在-001.json` / `证据-存在-001.md` |
| `TestCodeSourceDisplay` 是否存在、能否增持锁段 | ✓ 函数存在（`Main.cpp:11160`），夹具/WS/`requestAssets` 结构可增段；但工件写的 `FileStream` 是 .NET 类型，Main.cpp 是 C++ | 见 `主张-存在-003.json` / `证据-存在-003.md` |
| `GetOrLoadResource<ShaderLibrary>` 是否在 `RenderBackend_Vulkan.cpp` 真存在 | ✓ 真存在 5 处（789/809/825/838/906）；但「一直持有句柄」不成立 | 见 `主张-存在-002.json` / `证据-存在-002.md` |
| MODIFIED 要求名是否与生效规范逐字一致 | ✓ 逐字一致：change spec:3 与 `openspec/specs/editor-code-source-display/spec.md:21` 均为 `### Requirement: shader-library 提供者必须隐去 shLib 显示其实际编译源路径`；两行长度均 90，序数比较 `True` | PowerShell `[string]::Equals(..., Ordinal)` 输出 `True` |
| 真实 shLib 夹具路径是否存在 | ✓ `CAAssets/VulkanShaderLibrary.shLib`、`CAAssets/D3D12ShaderLibrary.shLib` 均存在 | `glob CAAssets/**/*.shLib` 命中两个文件 |
| `E_ASSET_ROOT` 失败通道是否真存在 | ✓ `EditorProtocol.cs:121` 有常量；`ExecuteListAssets` 的 `FailListAssets` 回 `ErrorAssetRoot` | `EditorService.cs:1080-1085`、`EditorProtocol.cs:121` |

## 二、未通过项（3 条 misleading）

1. **主张-存在-001**：`design.md:18` / `tasks.md:6` 把 `EditorService.cs:1994` 说成「读 .cs 源文件」。实际是 `ServeStatic` 的静态资源读取；`.cs` 只枚举、只 `File.Exists`，不读字节。改描述即可，不影响「1994 不动」的结论。
   - `openspec/changes/fix-editor-shlib-read-share/evidence/对抗验证/主张-存在-001.json`
   - `openspec/changes/fix-editor-shlib-read-share/evidence/对抗验证/证据-存在-001.md`

2. **主张-存在-002**：`proposal.md:5` / `design.md:11` / `spec.md:24` 把长期持锁者写成渲染器 `GetOrLoadResource<ShaderLibrary>`。代码里该调用经 `Batch` → `Deserialize` → `SubmitAndWait`，句柄是局部 `std::ifstream`，读完即析构；真正的长期写句柄在 `SerializeAll` 的 `WriteBatch` → `m_OStreamCache`。改成「IOManager 写批缓存」即可，修法与测试写句柄不变。
   - `openspec/changes/fix-editor-shlib-read-share/evidence/对抗验证/主张-存在-002.json`
   - `openspec/changes/fix-editor-shlib-read-share/evidence/对抗验证/证据-存在-002.md`

3. **主张-存在-003**：`design.md:11` / `tasks.md:7` 要求在 `Main.cpp` 里用 .NET 的 `FileStream(..., FileMode.Open, FileAccess.Write, FileShare.Read)`；Main.cpp 是 C++，全文 0 处这些类型/枚举。照字面写不能编译；若用 `std::ofstream` 默认构造会 `trunc` 截断 shLib。改成 Win32 `CreateFileA(..., GENERIC_WRITE, FILE_SHARE_READ, ..., OPEN_EXISTING, ...)` 即可，红/绿判据不变。
   - `openspec/changes/fix-editor-shlib-read-share/evidence/对抗验证/主张-存在-003.json`
   - `openspec/changes/fix-editor-shlib-read-share/evidence/对抗验证/证据-存在-003.md`

## 三、为什么不是 blocking

- 修复对象 1459 与既有写法 64-72 都真实存在，`FileShare.ReadWrite` 对写句柄冲突仍然对症。
- `TestCodeSourceDisplay` 函数真实存在，且已有临时夹具、WebSocket、`requestAssets` 结构；持锁段可以用 C++ Win32 句柄实现，红态（改回 `File.ReadAllBytes` 时 `E_ASSET_ROOT`/源条目缺失）仍可构造。
- 三处问题都只影响「工件描述是否准确」与「实现者照字面写是否会编译/截断」，修订文字或换 C++ 写法即可，没有把验收变成恒真，也没有让修复无法执行。
- MODIFIED 要求名逐字一致，不构成规范名漂移。

## 四、边界说明

本面只读核对，未改 proposal/design/tasks/specs，也未改产品代码/测试；新增文件仅为本面证据（3 份 claim JSON + 3 份证据 md + 本文件）。
