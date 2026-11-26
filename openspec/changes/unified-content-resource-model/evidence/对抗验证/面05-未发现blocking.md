# 面05：`build.py` 的 C# 构建 —— 本面未发现 blocking（1 条 misleading 另计）

攻击面：⑤ 工件点名「build.py C# 构建（`dotnet build Scripting.Managed`）」是否真实。时点：2026-11-27 00:19 前后。只读。

## 一、检索读数

```powershell
Select-String -Path build.py -Pattern 'build_managed|without.managed|without_managed'
# 10   python build.py --without-managed # 显式跳过托管侧（C#）：产物目录里不会有 Scripting.Managed.dll
# 997  def build_managed() -> None:
# 1001     要走"明知没有托管侧"的路，用显式开关 --without-managed（跳过提示在 main 里打印）。
# 1007         "或用 --without-managed 显式跳过托管侧。"
# 1116 # 所以 `--without-managed` 时照样跑，只打一行说明。
# 1648     without_managed = "--without-managed" in args
# 1722     if without_managed:
# 1724         print("  已跳过托管侧，C# 不可用（--without-managed）：产物目录里不会有 Scripting.Managed.dll")
# 1727             build_managed()
```

`build.py` 里 `dotnet build` 的调用（逐字，第 1024 行）：

```python
    completed = subprocess.run(
        [dotnet, "build", str(csproj), "-c", configuration, "-o", str(out_dir),
         f"-p:CascadedBindingDir={binding_dir}"],
        cwd=str(PROJECT_DIR),
    )
```

`dotnet` 缺失时的失败路径（逐字）：

```python
    dotnet = shutil.which("dotnet")
    if dotnet is None:
        raise RuntimeError(
            "缺少 .NET SDK：PATH 里找不到 dotnet 命令。装 .NET 8/9/10 SDK 后重试，"
            "或用 --without-managed 显式跳过托管侧。"
        )
```

## 二、结论

`build.py` 的 C# 构建**真实存在**：`build_managed()` 负责 `dotnet build Scripting.Managed.csproj` + 产物拷贝到 `bin/`（与 `CSharpHost.dll` 同目录），缺 SDK 时显式失败，有 `--without-managed` 开关。工件「build.py C# 构建」这个点名成立。本面未发现 blocking。

## 三、指向的缺陷

`build_managed()` 是**单工程硬编码 + 4 个文件名拷贝白名单**（逐字 `for name in ("Scripting.Managed.dll", "Scripting.Managed.runtimeconfig.json", "Scripting.Managed.deps.json",`），而 tasks 1.1 要求「build.py 编两工程」、design D1 要求「`Assembly.LoadFrom(GameScripts.dll)`」——落点与解析基准未定义。详见 `主张-存在-003.json` / `证据-存在-003.md`（判为 misleading，非 blocking：函数与符号都在，缺的是改点与落点的点名）。
