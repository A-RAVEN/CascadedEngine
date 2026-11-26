# 面02：`[UnmanagedCallersOnly]` Boot/Tick 入口（`Host.cs`）—— 本面未发现 blocking

攻击面：② 工件点名的托管入口是否真实存在、名字是否对得上。时点：2026-11-27 00:19 前后。只读。

## 一、检索读数

```powershell
Select-String -Path 'Scripting\Managed\Host.cs' -Pattern 'UnmanagedCallersOnly'
# 18   /// 所有入口都是 [UnmanagedCallersOnly] 静态方法，且都被 try/catch 包住 ——
# 39       [UnmanagedCallersOnly]
# 226      [UnmanagedCallersOnly]
# 281      [UnmanagedCallersOnly]
# 1392     [System.Runtime.InteropServices.UnmanagedCallersOnly]
```

四个入口逐条（`Host.cs`）：

```csharp
        [UnmanagedCallersOnly]
        public static int Boot(IntPtr apiPointer)          // 第 39–40 行
```

```csharp
        [UnmanagedCallersOnly]
        public static int Shutdown()                       // 第 226–227 行
```

```csharp
        [UnmanagedCallersOnly]
        public static int Tick(double deltaSeconds)        // 第 281–282 行
```

```csharp
        [System.Runtime.InteropServices.UnmanagedCallersOnly]
        public static int GetLastError(byte* dst, int cap) // 第 1392–1393 行
```

## 二、引擎侧解析的名字与签名（逐字，`CSharpHost/private/CSharpHost.cpp`）

```cpp
			int rc = m_loadAssembly(assemblyPath.c_str(), typeName.c_str(), L"Boot",
				UNMANAGEDCALLERSONLY_METHOD, nullptr,
```

```cpp
			rc = m_loadAssembly(assemblyPath.c_str(), typeName.c_str(), L"Tick",
				UNMANAGEDCALLERSONLY_METHOD, nullptr,
```

```cpp
			rc = m_loadAssembly(assemblyPath.c_str(), typeName.c_str(), L"GetLastError",
				UNMANAGEDCALLERSONLY_METHOD, nullptr,
```

```cpp
			rc = m_loadAssembly(assemblyPath.c_str(), typeName.c_str(), L"Shutdown",
				UNMANAGEDCALLERSONLY_METHOD, nullptr,
```

```cpp
		using BootFn = int32_t (*)(EngineApi*);
		using TickFn = int32_t (*)(double);
		using LastErrorFn = int32_t (*)(char*, int32_t);
		using ShutdownFn = int32_t (*)();
```

→ 名字与签名逐一对应（`int Boot(IntPtr)` ↔ `int32_t(*)(EngineApi*)`；`int Tick(double)` ↔ `int32_t(*)(double)` 等）。

## 三、结论

`[UnmanagedCallersOnly]` 的 `Boot` / `Tick` / `Shutdown` / `GetLastError` 四个入口真实存在、位置在托管程序集 `Scripting/Managed/Host.cs`，与 `CSharpHost` 逐字解析的字符串一致。本面未发现 blocking。

## 四、附注（不构成阻断）

1. **「入口在引擎侧」这句措辞与实测相反**：design Context 逐字「`EnableDynamicLoading` 供 hostfxr 一次加载；[UnmanagedCallersOnly] Boot/Shutdown/Tick 入口在引擎侧」——四个入口在**托管程序集**（`Scripting/Managed/Host.cs`），不在 C++ 引擎侧；design D1 第 16 行的说法（「引擎程序集＝现 `Scripting.Managed`：……+ [UnmanagedCallersOnly] 入口」）才是准确的。两处说法不一致，但都指向同一批真实符号，不构成阻断。
2. **`Assembly.LoadFrom` 的落点**：design D1 逐字「引擎 Boot 后 `Assembly.LoadFrom(GameScripts.dll)`」——`Assembly.LoadFrom` 是 .NET API，只能由托管侧调；全仓源码里它 0 命中（正因如此才叫「应新增」）。这句里的「引擎」实际只能是「引擎程序集（托管侧）」，写进 tasks 时要点名落点是 `Host.Boot` 内部还是 `IGameScript` 加载器；具体落点/基准目录问题记在 `主张-存在-003.json`。
