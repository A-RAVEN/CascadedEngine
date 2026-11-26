# 面04：`Scripting.Managed.csproj`（`EnableDynamicLoading` / 绑定 `Include`）—— 本面未发现 blocking

攻击面：④ 工件点名「`EnableDynamicLoading` 供 hostfxr 一次加载」「生成绑定编进引擎」是否真实。时点：2026-11-27 00:19 前后。只读。

## 一、读文件原文（`Scripting/Managed/Scripting.Managed.csproj`）

```xml
  <PropertyGroup>
    <TargetFramework>net8.0</TargetFramework>
    <RollForward>LatestMinor</RollForward>
    <EnableDynamicLoading>true</EnableDynamicLoading>
    <AllowUnsafeBlocks>true</AllowUnsafeBlocks>
    <Nullable>disable</Nullable>
    <ImplicitUsings>disable</ImplicitUsings>
    <AssemblyName>Scripting.Managed</AssemblyName>
    <RootNamespace>Scripting.Managed</RootNamespace>
    <InvariantGlobalization>true</InvariantGlobalization>
    <GenerateDocumentationFile>false</GenerateDocumentationFile>
    <Deterministic>true</Deterministic>
    <CopyLocalLockFileAssemblies>true</CopyLocalLockFileAssemblies>
  </PropertyGroup>
```

```xml
  <PropertyGroup>
    <CascadedBindingDir Condition="'$(CascadedBindingDir)' == ''">$(MSBuildThisFileDirectory)..\..\out\build\x64-debug\codegen\bindings</CascadedBindingDir>
  </PropertyGroup>

  <ItemGroup>
    <CascadedBindingFile Include="$(CascadedBindingDir)\*.Bindings.cs" />
  </ItemGroup>

  <Target Name="CascadedCheckBindings" BeforeTargets="BeforeCompile">
    <Error Condition="!Exists('$(CascadedBindingDir)')"
           Text="找不到生成的绑定目录 $(CascadedBindingDir) —— 先跑 python build.py（它会把 --emit-binding 的产物写到那里），或显式传 /p:CascadedBindingDir=&lt;目录&gt;" />
    <Error Condition="'@(CascadedBindingFile)' == ''"
           Text="$(CascadedBindingDir) 里没有任何 *.Bindings.cs —— 绑定没有生成，托管侧不能凭空编译" />
  </Target>

  <ItemGroup>
    <Compile Include="@(CascadedBindingFile)" />
  </ItemGroup>
```

## 二、检索读数

```powershell
Select-String -Path 'Scripting\Managed\Scripting.Managed.csproj' -Pattern 'EnableDynamicLoading|CascadedBindingFile|Compile Include|EnableDefaultCompileItems'
# 5  EnableDynamicLoading 说明（注释）
# 11 <EnableDynamicLoading>true</EnableDynamicLoading>
# 44 <CascadedBindingFile Include="$(CascadedBindingDir)\*.Bindings.cs" />
# 50 <Error Condition="'@(CascadedBindingFile)' == ''" ...
# 56 <Compile Include="@(CascadedBindingFile)" />
# （EnableDefaultCompileItems 0 命中 = 默认通配开着）
```

`out/build/x64-debug/codegen/bindings/` 下真实存在 128 个 `*.Bindings.cs`（`Get-ChildItem -Filter *.Bindings.cs | Measure-Object` = 128），绑定 `Include` 有实际内容可编。

## 三、结论

- `EnableDynamicLoading` **真实在**（第 11 行），这就是 `Scripting.Managed.runtimeconfig.json` 的来源，与 `面01` 的加载链对得上。
- 「生成绑定编进引擎」**真实在**（`CascadedBindingFile` 通配 + `Compile Include`），且缺目录/空目录都会报错（不是静默少编译）。
- 本面未发现 blocking。

## 四、附注（不构成阻断）

1. 工程**没有** `EnableDefaultCompileItems=false`，编译项是「工程目录递归通配 + 显式绑定 Include」。因此只要把 `UserScript.cs` 移出 `Scripting/Managed/`，引擎工程自然不再编它（不需要改 csproj）——这一点支持 design D2 的「引擎 .cs 留 Scripting/Managed」。
2. 但新建的**游戏工程**不能照抄这个形状：`CAResources/` 在工程目录之外，默认通配收不到，必须显式 `<Compile Include="..\..\CAResources\**\*.cs" />`（并通常配 `EnableDefaultCompileItems=false`，否则游戏工程只编自己目录）；此外游戏工程引用引擎的类型时同样要传 `CascadedBindingDir`（引擎侧绑定的 `Scripting.Generated.Bindings.*` 已编进引擎 dll，引用工程即可，不必重复编）。工件未点名这两点，属实施提示。
