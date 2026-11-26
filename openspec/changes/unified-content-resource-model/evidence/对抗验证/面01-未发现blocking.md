# 面01：`hostfxr` / `nethost` / `runtimeconfig` 加载链 —— 本面未发现 blocking

攻击面：① 工件点名的 hostfxr 加载链（`CSharpHost`）是否真实存在。时点：2026-11-27 00:19 前后。只读。

## 一、检索与命中读数

```powershell
$f='CSharpHost\private\CSharpHost.cpp'
foreach($k in @('get_hostfxr_path','hostfxr_initialize_for_runtime_config','hostfxr_get_runtime_delegate',
                'hostfxr_close','load_assembly_and_get_function_pointer','runtimeconfig','nethost.h','hostfxr.h')){
  (Select-String -Path $f -Pattern ([regex]::Escape($k)) -AllMatches | Measure-Object).Count
}
# get_hostfxr_path = 2
# hostfxr_initialize_for_runtime_config = 4
# hostfxr_get_runtime_delegate = 3
# hostfxr_close = 9
# load_assembly_and_get_function_pointer = 4
# runtimeconfig = 6
# nethost.h = 1
# hostfxr.h = 1
```

```powershell
Get-ChildItem -Recurse -File -Include *.cpp,*.h,*.cs,*.py |
  Where-Object { $_.FullName -notmatch '\\openspec\\|\\docs\\|\\out\\|\\obj\\|\\bin\\' } |
  Select-String -Pattern 'get_hostfxr_path|hostfxr_initialize_for_runtime_config' -List |
  Select-Object -ExpandProperty Path
# 全仓只有一份：E:\Projects\CascadedEngine\CSharpHost\private\CSharpHost.cpp
```

## 二、读文件原文（逐字，`CSharpHost/private/CSharpHost.cpp`）

```cpp
// 它只做四件事：定位 hostfxr → 拉起运行时 → 找到托管侧 Boot / Tick 的入口 → 每帧调一次 Tick。
// 不链接 CoreCLR（hostfxr 是运行时 LoadLibrary 出来的），所以换 .NET 版本不用重编本模块。
```

```cpp
#include <nethost.h>
...
#include <hostfxr.h>
```

```cpp
			int rc = get_hostfxr_path(buffer, &size, nullptr);
```

```cpp
			m_initFn = reinterpret_cast<hostfxr_initialize_for_runtime_config_fn>(
				::GetProcAddress(m_hostfxrLibrary, "hostfxr_initialize_for_runtime_config"));
			m_getDelegateFn = reinterpret_cast<hostfxr_get_runtime_delegate_fn>(
				::GetProcAddress(m_hostfxrLibrary, "hostfxr_get_runtime_delegate"));
```

```cpp
			Fail("找不到托管侧的 runtimeconfig.json：" + ToUtf8(configPath));
```

```cpp
			return Utf8ToWide(ExeDirectory() + "\\Scripting.Managed.runtimeconfig.json");
```

配置注入点也存在：`CSharpHost/README.md` 的环境变量表逐字 `| `CASCADED_CSHARP_RUNTIMECONFIG` | 指定托管侧的 `runtimeconfig.json` 路径 | `<bin>\Scripting.Managed.runtimeconfig.json` |`。`CSharpHost/CMakeLists.txt` 里 `nethost` 从已装 Host pack 取最新一份（不写死版本），找不到不让构建失败、运行期报错 —— 与 README「nethost 找不到时…运行期报错」一致。

## 三、结论

工件对加载链的描述（定位 `hostfxr`、按 `runtimeconfig.json` 拉起、取 `[UnmanagedCallersOnly]` 入口、托管回调）**与真实源码逐项对得上**：`get_hostfxr_path` → `hostfxr_initialize_for_runtime_config` → `hostfxr_get_runtime_delegate`（`hdt_load_assembly_and_get_function_pointer`）→ 关闭时 `hostfxr_close`（故意不 `FreeLibrary`）。本面未发现 blocking。

（`Scripting.Managed.runtimeconfig.json` 由 `Scripting/Managed/Scripting.Managed.csproj` 的 `EnableDynamicLoading` 产出，见 `面04-未发现blocking.md`。）
