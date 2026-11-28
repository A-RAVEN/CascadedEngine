# Tasks: fix-editor-shlib-read-share

> 验收口径：每条给「命令 / 产物 + 期望读数」，期望写死；红态存 evidence/。构建唯一 python build.py --config Debug。临时文件 %TEMP% 用完即清，证据只进本 change evidence/。实现类子 agent，构建/测试/视觉主循环。

## 1. 修复 + 红态测试
- [x] 1.1 `Scripting/Managed/Editor/EditorService.cs` 主线程读 shLib 字节处（`TryCollectShaderSourceFiles` 内 1459 `File.ReadAllBytes(shaderLibraryFullPath)`）改为 `FileStream(fullPath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)` + 读循环，照 `AssetDatabase.ReadAllBytes`（AssetDatabase.cs:64-72）既有写法；只改这一处（1994 是 ServeStatic 读静态页，不动）。验收：构建过；1.2 红态测试修后绿。
- [x] 1.2 `Test/GPUBackendTester/Main.cpp`（C++）的 `TestCodeSourceDisplay` 增持锁红态段：用 **Win32 `CreateFileW(shLib 路径, GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)`** 持锁**两个 shLib（Vulkan + D3D12 各一个句柄）**（不截断；不用 .NET FileStream、不用会截断的 std::ofstream），保持打开期间发 list-assets，断言完整 7 条源条目、**`Shaders/Shared.slang` 仍在**、**shader-source-missing（Missing）仍在**、无 `E_ASSET_ROOT`；`CloseHandle` 收尾。验收：独立进程过；**两种红态各能红**——① 把 1.1 改回 `File.ReadAllBytes` 时该段红（E_ASSET_ROOT）；② 把读改成「catch IOException 后跳过被锁库」时该段红（两个库都跳过 → 丢 Missing → 6 条）。红态读数存 evidence/1.2-*.txt。

## 2. 验收（主循环）
- [x] 2.1 构建 + 回归：python build.py --config Debug 成功；TestCodeSourceDisplay 独立过；run-all 两后端各 22 条全 pass 零差异（docs/testing.md:251）；CoreTests PASSED 26（docs/testing.md:29）；绑定基线 缺失0/不一致0/多余0（Tools/CodeGen/check_binding_baseline.py）。验收：全过（evidence/2.1-*.txt）。
- [x] 2.2 真实编辑器视觉：`CASCADED_EDITOR=1` + `CASCADED_EDITOR_PORT=18390` + `CASCADED_EDITOR_PROJECT_ROOT=E:\Projects\CascadedEngine` + `CASCADED_EDITOR_SOURCE_DISPLAY=on`，承载 `GPUBackendTester.exe --backend vulkan --test TestCSharpWindow --show-window-seconds 600`（cwd=bin）重开编辑器；capture.ps1 抓窗 + read_image 核对。验收：dock 显示内容根文件夹树**共 30 条**（29 源文件叶子：.slang×16/.hlsl×4/.hslang×4/.png×2/.cs/.fbx/.hdr 各 1，+ 1 source-omitted）、顶层目录 Game/Images/Models/Shaders；启动日志 MUST 有「源显示已注册」、MUST NOT 有「读 shLib 字节失败」/「内容根不可用」。evidence/2.2-截图.png + 核对记录（写死 30 条与目录）。

## 修订记录（对抗审查首轮，五面 17 条 claim：2 blocking + 15 misleading，主循环复核归并修订）
1. **持有者归因**（溯源-001 blocking、存在-002、影响-001、一致-001）：改前 proposal/design/spec 写「渲染器 GetOrLoadResource<ShaderLibrary> 一直持有 shLib 句柄」。实测 GetOrLoadResource 经 IOBatch 读、ifstream 在 SubmitAndWait 内读完即关（IOManager.cpp:392），不长期持句柄；真持有者是 IOManager 写批流缓存 m_OStreamCache（SerializeAll→WriteBatch 落盘后不关流、进程寿命，AssetDatabase.cs:68-70/ResourceAssetProbe.cs:78 注释点名）。改后：持有者统一写「IOManager 写批流缓存」，渲染器读完即关。修法（FileShare.ReadWrite）不变。
2. **红态锁哪个 shLib**（影响-002 blocking、验收-002）：改前 1.2 只说「持锁临时 shLib」未点名。Vulkan 夹具 {Alpha,Beta,Missing} 是 D3D12 {Alpha,Beta,Missing,Shared} 真子集，锁 Vulkan 时「吞异常跳过被锁库」仍补齐 7 条测不出。改后：钉死锁 D3D12、断言 Shaders/Shared.slang 仍在，并加「吞异常跳过」第二红态。
3. **C++/Win32 持锁**（存在-003、验收-001）：改前 design/tasks 用 .NET FileStream/FileMode/FileShare 描述（Main.cpp 是 C++ 编译不了），且 std::ofstream 默认 trunc 会截断夹具致假红。改后：Win32 CreateFileW(GENERIC_WRITE, FILE_SHARE_READ, OPEN_EXISTING) + CloseHandle，不截断。
4. **1994 引用**（溯源-002、存在-001、影响-003）：改前「1994 读 .cs 源文件」。实测 1994 在 ServeStatic 读 editor-web 静态页；C# 源由 TryCollectCSharpSourceFiles 枚举（不读字节）。改后：1994 描述为 ServeStatic 静态页，「不动」结论保留。
5. **ReadWrite 保证边界**（溯源-003、影响-004）：改前 spec「持锁时 MUST 仍产源条目」无条件。改后：限定「共享相容、已 flush 且不再写」；独占持有者仍显式失败不静默；并发写撕裂由既有提取校验显式报错（非快照）。
6. **spec 场景主语与变异指令**（一致-003、一致-004）：改前 clause 无主语、新场景混入「改回 FileShare.Read 时 MUST 红」变异指令。改后：clause 点名「主线程读（EditorService.TryCollectShaderSourceFiles，非提供者）」；变异红态指令挪去 tasks 1.2，spec 场景只留行为。
7. **2.2 视觉判据**（验收-003）：改前 2.2 只「显示树、无 E_ASSET_ROOT」（跳过 shLib 与正确读同貌，弱）。改后：写死共 30 条（主循环实测清点 29 源叶子+1 source-omitted）+ 顶层目录 + 启动命令/端口/抓窗方式 + 日志「有源显示已注册、无读 shLib 字节失败」。
8. **path 基准遗留**（一致-002，不改）：delta 逐字保留生效规范「path=相对工程根」（unified 后实现为相对内容根）属既有规范遗留不一致，按「只加读共享 clause、不顺手动 path 基准」约束保留，不在本修复范围（另案处理）。
9. **红态②假绿→锁两个 shLib**（apply 实测，主循环红态变异发现）：改前 1.2/design D2/spec 场景「锁 D3D12 超集、断言 Shared 仍在」。实测红态②（catch IOException return true 吞错跳过）RED2_EXIT=0 假绿——只锁 D3D12 时吞错跳过它，Vulkan shLib 仍产 Missing、内容根枚举仍直产 Shared.slang（.slang 扩展名映射直产不依赖 shLib），条目仍 7。改后：锁两个 shLib（Vulkan+D3D12），断言加「shader-source-missing（Missing）仍在」；吞错跳过两个库丢 Missing → 6 条 → 红。依据：apply 红态实测（溯源）；判据加严（多锁一个库 + 多断言一条独有产出），未放松。