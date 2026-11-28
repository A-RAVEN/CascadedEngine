# Design: fix-editor-shlib-read-share

## D1 修法照既有写法（不发明新模式）

`AssetDatabase.ReadAllBytes`（`Scripting/Managed/Assets/AssetDatabase.cs:64-72`）已确立同仓库标准：原生 IOManager 写批流缓存持有文件句柄（写后不关流），默认 `File.ReadAllBytes` 的 `FileShare.Read` 与已有写句柄冲突，故显式 `new FileStream(fullPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)` + 读循环。**主线程**读 shLib 处（`EditorService.TryCollectShaderSourceFiles`，1459）照搬这一写法；提供者 `ShaderSourceDisplayProvider.Describe` 仍纯投影、不碰文件系统。不引入新共享模式、不改其它读。

持有者：IOManager `m_OStreamCache` 写批 ofstream（`SerializeAll → WriteBatch` 落盘 shLib 后常驻，模块析构才关）。渲染器 `GetOrLoadResource<ShaderLibrary>` 读完即关，不持句柄。

## D2 红态构造（能失败，C++/Win32）

`Test/GPUBackendTester/Main.cpp` 是 C++，**不能用 .NET FileStream**；也不可用本文件惯用的 `std::ofstream(..., ios::trunc)`（会把 shLib 夹具截成 0 字节，红态变「字节过短」假红）。持锁用 **Win32 `CreateFileW(shLibPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)`**（不截断、写访问+共享读，模拟写流缓存持有），保持打开期间发 list-assets，收尾 `CloseHandle`。

**两个 shLib 都锁（Vulkan + D3D12）**：apply 实测发现只锁 D3D12 时红态②假绿——吞错跳过 D3D12 后，Vulkan shLib 仍产 Missing（shader-source-missing）、内容根枚举仍直产 `Shaders/Shared.slang`（.slang 由扩展名映射直产，不依赖 shLib），条目仍 7 → 测不出吞错。故两个库都持锁，使**纯靠 shLib 映射的 shader-source-missing 条目（Missing，无对应 .slang）**依赖至少读出一个库。断言完整 7 条、`Shaders/Shared.slang` 仍在、**shader-source-missing（Missing）仍在**：
- 修后（`FileShare.ReadWrite`）：两个库都读出 → 7 条齐全含 Shared + Missing、无 `E_ASSET_ROOT`。
- 修前（`File.ReadAllBytes`/`FileShare.Read`）：两个库都冲突 → `E_ASSET_ROOT`、源条目缺失 → 红。
- 吞异常跳过被锁库的错误修法：两个库都跳过 → 丢 Missing → 6 条 → 红。
红态读数存 evidence/。

## D3 保证边界（不写宽）

`FileShare.ReadWrite` 只解共享位、**不是快照**：保证「共享相容且持有者已 flush、不再写」时打开成功并读到完整字节。独占持有者（`FILE_SHARE_NONE`）仍冲突 → 显式 `E_ASSET_ROOT`（不静默）；并发写中读可能撕裂 → 既有 `TryExtractShaderSourcePaths` 的「声明 N 条/提取 M 条」校验显式报错。本修复不承诺并发写一致性，红态只测「持锁不写」。

## D4 范围

只改 1459 一处读；1994 是 `ServeStatic` 读 editor-web 静态页（非读 .cs），不动。C# 源由 `TryCollectCSharpSourceFiles` 枚举（`Directory.EnumerateFiles` + `File.Exists`，不读字节），无此冲突。不改前端/注册表/绑定面。