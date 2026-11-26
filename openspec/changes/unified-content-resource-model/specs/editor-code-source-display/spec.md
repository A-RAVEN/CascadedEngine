## MODIFIED Requirements

### Requirement: C# 脚本必须经注册显示资源隐去 dll 只显示手写 cs 源

MUST 有「显示资源注册表」`RegisterDisplayResource(kind, path, provider)`。注册 **(csharp-script, "GameScripts.dll", CSharpSourceDisplayProvider)**（游戏程序集，取代 Scripting.Managed.dll）。该提供者 MUST NOT 产 dll 条目，MUST 扫**内容根 CAResources 的用户 .cs**（取代 Scripting/；引擎 .cs 不显示）产源条目（kind=csharp-source，**path 相对 CAResources**，取代相对工程根）。生成绑定源明示略去+取回目录保留。主线程扫源填 context，提供者纯投影。

#### Scenario: dll 隐去内容根用户 cs 源显现

- **WHEN** 注册 C# 显示资源 + 内容根预置用户 .cs（含 obj 干扰），list-assets
- **THEN** MUST NOT 含 dll 条目；MUST 含每个用户 .cs 源条目（path 相对 CAResources/kind=csharp-source）；obj MUST NOT 出现；引擎 .cs（Scripting/Managed）MUST NOT 出现

#### Scenario: 生成绑定源明示略去可取回

- **WHEN** 核对生成绑定源处置
- **THEN** MUST 有标记说明略去 + 取回目录路径；MUST NOT 无标记静默隐藏