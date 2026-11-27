# 本面未发现 blocking：⑤「绑定产物逐字节不变 / C# 工程拆分是否动 CodeGen」

- 面：影响面与静默降级 / ⑤ 绑定产物逐字节不变声称
- 结论：**本面未发现 blocking**。C# 工程拆分不进入 CodeGen 的输入，也不改生成器；「不动 CodeGen」在机制上成立。唯一的缺陷是验收口径不可复现，已单独记在 `主张-影响-015`（misleading）。

## 一、CodeGen 的输入只有原生头，没有 C#

`build.py` 的接入清单 `CODEGEN_ANNOTATED` 从第 62 行开始到第 178 行结束，共 **77 条**，逐条形如 `("头文件路径", "类型名", "归属目录")`；实测：

```powershell
$lines = Get-Content "build.py"
$start = ($lines | Select-String -Pattern '^CODEGEN_ANNOTATED = \[').LineNumber
$end = $start + 1
while ($lines[$end-1] -ne ']') { $end++ }
$entries = $lines[($start)..($end-2)] | Where-Object { $_ -match '^\s*\("' }
"entries: $($entries.Count)"
"entries with .cs: $($entries | Where-Object { $_ -match '\.cs"' }).Count"
"entries with .h: $($entries | Where-Object { $_ -match '\.h"' }).Count"
```

实测输出：

```
entries: 77
entries with .cs: 0
entries with .h: 77
```

即：**CodeGen 只解析原生头**（再由 `--emit-binding` 产出 `.Bindings.cs` / `.Bindings.cpp` / 登记分片）。C# 工程拆分只决定「手写 .cs 由哪个 csproj 编」，不可能改生成器输出。

## 二、build.py 里 `Scripting` 的引用都在托管构建段

```powershell
Select-String -Path "build.py" -Pattern "Scripting"
```

实测 6 行：第 10 行（`--without-managed` 提示）、第 1009 行（`Scripting.Managed.csproj` 路径）、第 1036/1037 行（拷贝 `Scripting.Managed.dll` 等）、第 1202 行（注释）、第 1724 行（跳过提示）。没有任何一行把 `Scripting/Managed` 的 `.cs` 喂给 CodeGen。

## 三、生成绑定由引擎工程编入

`Scripting/Managed/Scripting.Managed.csproj`：

```xml
<CascadedBindingFile Include="$(CascadedBindingDir)\*.Bindings.cs" />
```

```xml
<Compile Include="@(CascadedBindingFile)" />
```

产物目录由构建脚本注入：

```python
    binding_dir = BUILD_DIR / "codegen" / "bindings"
    ...
         f"-p:CascadedBindingDir={binding_dir}"],
```

生成文件首行自述：

```text
// 由 CodeGen --emit-binding 生成，勿手改。
```

## 四、结论与残余风险

- **未发现 blocking**：C# 工程拆分（新 csproj、迁移 UserScript.cs、公开糖层）都是 C# 手写文件层面的改动；`CODEGEN_ANNOTATED` 0 条 .cs、build.py 的 CodeGen 段不读 C#、生成产物只被引擎 csproj 消费——「绑定产物逐字节不变」在机制上可以成立，`proposal.md` 的「不动 CodeGen」有依据。
- **残余风险（非 blocking，已提示）**：如果有人为了实现「游戏工程能看到生成的绑定类型」而改生成器的可见性（把生成的 `internal` 改成 `public`），或把 `$(CascadedBindingDir)\*.Bindings.cs` 也 Include 进游戏工程，那就会改/复制绑定产物，与「逐字节不变」冲突。工件没有写这一条护栏；建议在 design D1 加一句「生成绑定只编进引擎工程，游戏工程 MUST NOT Include `*.Bindings.cs`」，成本一行。
- **验收口径问题**见 `主张-影响-015`（tasks 5.3 的「0/0/0」缺基线/目录/命令）。
