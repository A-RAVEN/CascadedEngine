# 面08：`IGameScript` / `GameScripts` / `Cascaded.Game` 当前不存在（应新增）—— 本面未发现 blocking

攻击面：⑧ 工件写「应新增」的三个名字是否确实不存在（若其实已存在，则是工件写错；若确不存在，则「新建」表述成立）。时点：2026-11-27 00:19 前后。只读。

## 一、零命中读数（源码，排除 obj/bin/out）

```powershell
foreach($k in @('OnShutdown','IGameScript','GameScripts','Cascaded.Game','Assembly.LoadFrom','LoadFrom','AssemblyLoadContext')){
  (Get-ChildItem -Recurse -File -Include *.cs,*.cpp,*.h,*.csproj,*.py,*.sln |
     Where-Object { $_.FullName -notmatch '\\obj\\|\\bin\\|\\out\\' } |
     Select-String -Pattern ([regex]::Escape($k)) | Measure-Object).Count
}
# OnShutdown          = 0
# IGameScript         = 0
# GameScripts         = 0
# Cascaded.Game       = 0
# Assembly.LoadFrom   = 0
# LoadFrom            = 0
# AssemblyLoadContext = 0
```

```powershell
Get-ChildItem -Recurse -File | Where-Object { $_.Name -match 'GameScript|IGameScript|Cascaded\.Game' }
# 空 —— 无任何同名文件

Get-ChildItem -Recurse -File -Include *.csproj,*.sln,*.slnx |
  Where-Object { $_.FullName -notmatch '\\obj\\|\\bin\\|\\out\\' }
# Scripting\Managed\Scripting.Managed.csproj   ← 全仓唯一工程文件；无 *.sln
```

## 二、对照工件表述

| 名字 | 工件表述（逐字） | 实测 |
|---|---|---|
| `IGameScript` | design D1「反射找实现 `IGameScript`（OnEngineReady/Tick/OnShutdown，定义在引擎）的类型」；tasks 1.1「引擎定义 `IGameScript`」 | 0 命中 —— 确为**应新增**，表述成立 |
| `GameScripts` | design D1「AssemblyName GameScripts」「产出 GameScripts.dll」；tasks 1.1「GameScripts.dll 产出」 | 0 命中 —— 确为**应新增**，表述成立 |
| `Cascaded.Game` | design D1「新工程 `Cascaded.Game`（AssemblyName GameScripts）」；tasks 1.1「新建 `Cascaded.Game` csproj」 | 0 命中、无同名工程文件 —— 确为**应新增**，表述成立 |
| `Assembly.LoadFrom(...)` 加载游戏 | design D1「引擎 Boot 后 `Assembly.LoadFrom(GameScripts.dll)`」 | 0 命中 —— 确为**应新增**，表述成立 |

## 三、结论

三个名字（外加 `Assembly.LoadFrom` 加载动作）在全仓源码、工程文件、文件名三个层面都是 0 命中，与工件「新工程 / 应新增」的定位一致。**本面未发现 blocking。**

## 四、附注（不构成阻断）

1. 工件给了**工程名**（`Cascaded.Game`）与**程序集名**（`GameScripts`），但没给工程文件的**目录/路径**（全仓唯一 csproj 在 `Scripting/Managed/`）。tasks 1.1 的「新建 `Cascaded.Game` csproj」执行时需自定目录——建议与 `Scripting/` 平级放在仓库根，且**不要**放到 `CAResources/` 下（否则游戏工程自己的默认通配会把内容根 .cs 收两次）。
2. 程序集名与工程名不同（`Cascaded.Game` vs `GameScripts`）是工件明确写了的（`<AssemblyName>GameScripts</AssemblyName>` 一类的写法），不是矛盾；但 build/加载两侧都必须按「工程名 ≠ 产物名」处理。
