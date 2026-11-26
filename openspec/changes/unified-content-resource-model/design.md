# Design: unified-content-resource-model

## Context

现状：`Scripting.Managed` 单程序集＝**引擎全部托管代码**（Host/Editor/绑定/糖层/资产框架 + UserScript 探针/场景钩子）。UserScript 是**引擎测试/探针代码**：public static class，被 Host.cs(25)/SceneProbe.cs(7)/SceneRuntime.cs(2) 静态引用 30 处（4 渲染探针+3 Release+场景 OnStart/OnUpdate+读数属性），用 internal 糖层类型。**今天没有独立游戏层**。shader 导入/源导入器源根已是 CAResources。浏览器平铺 path+kind，枚举根=CAAssets（产物）。

Unity 参照（核实）：Project 窗口=Assets/ 源文件夹树、Library/ 隐藏、Assets 混放脚本/纹理/模型；引擎/用户程序集分离（UnityEngine 模块化 vs Assembly-CSharp）。

## Goals / Non-Goals
**Goals:** 统一内容根混放；游戏层=内容根用户代码（新）；脚本资源；浏览器源文件夹树+产物隐藏。
**Non-Goals:** 热重载/身份重设计/③cook/自由 dock；**不迁移 UserScript/引擎探针**（它们是引擎）。

## Decisions

### D1 引擎/游戏拆分＝引擎保留现有 + 游戏为新增内容（不迁 UserScript）
- **引擎**＝Scripting.Managed **原样保留**（含 UserScript/探针/Host/Editor），TestScriptHost/TestCSharp* 不受影响。
- **游戏**＝新工程 `Scripting/Game/Cascaded.Game.csproj`（AssemblyName GameScripts，TFM net8.0 同引擎，ProjectReference 引擎），**只编内容根用户 .cs**（`<Compile Include="..\..\CAResources\**\*.cs">`，显式收工程外文件）。初始放一个示例 `CAResources/Game/GameEntry.cs` 实现 `IGameScript`。
- **IGameScript**（引擎定义，public interface）：`OnEngineReady()/OnStart()/OnUpdate(double dt)`（**真实钩子名**，实例方法）。引擎 Boot+绑定后 `Assembly.LoadFrom(<exe目录>\GameScripts.dll)`（绝对路径，同 Scripting.Managed 做法），反射找 IGameScript 实例调钩子。游戏只用了引擎 **public** API（示例用 public log/scene；不暴露 internal，避免 CS0122）。
- 引擎 dll 不含**游戏**类型（GameEntry）；UserScript 仍是引擎类型（不算用户游戏代码）。

### D2 统一内容根＝CAResources，用户游戏 .cs 混放
- CAResources 为单一内容根：Shaders/Images/Models + 用户功能文件夹（.cs 混放）。**引擎 .cs 留 Scripting/Managed，不迁**。游戏工程编 CAResources/**/*.cs。
- 不搬现有文件（现有 CAResources 无 .cs）；新增示例 GameEntry.cs 验证混放。

### D3 扫描器（shader/源导入器源根已是 CAResources，无空改动）
- 游戏编译扫 CAResources/**/*.cs（新增）。shader 导入/源导入器源根**已是** CAResources（不改，删空改动声称）。各认扩展名。

### D4 脚本资源＝注册 dll + 浏览源（注册表无 kind，kind 是显示层）
- GameScripts.dll 经**脚本导入器**（C# ResourceImporterBase，Produce→管线内部 RegisterResource）注册，`HasResource("GameScripts.dll")` 真。**注册表无 kind 参数**，kind 只在显示层；不写「注册表 kind=script」。
- 显示：源 .cs 经提供者 kind=csharp-source 浏览；GameScripts.dll 是产物**隐藏**。

### D5 浏览器源文件夹树（MODIFIED 既有体系）
- 枚举根改 **CAResources**（内容根），不再 CAAssets。源文件按目录派生可展开树，文件叶子。
- **未知扩展名落 file 种类（保留现有行为，不静默丢）**；.hdr/.fbx/.hlsl/.hslang/.txt 都显示（file 或专类）。**产物按 kind 隐藏**（shader-library/script/texture/mesh），不按扩展名白名单丢。
- MODIFIED editor-asset-browser + editor-code-source-display + source-importers：路径基准改相对 CAResources、夹具改源文件、产物隐藏；重写三用例夹具/断言（改前改后对照）。

### D6 路径统一相对 CAResources
- 所有提供者 path 相对 CAResources（删双基准）。MODIFIED editor-code-source-display 路径要求。

### D7 build/加载/缺失语义
- build.py 编两工程（引擎+游戏），bin 拷贝清单加 GameScripts.dll（+runtimeconfig）。LoadFrom 绝对 exe 目录。**缺 GameScripts.dll → 显式失败**（错误码+日志点名，同缺 Scripting.Managed 口径），不静默「引擎照跑无游戏」。

### D8 热重载延后（另批）。

## Risks
- [游戏加载链] LoadFrom+反射 IGameScript 是新增风险；ALC 同一性须判据（引擎默认 ALC，LoadFrom 进 Default）。
- [MODIFIED 面大] 浏览器/源显示/导入器三体系夹具+断言重写，须改前改后对照、不放松判据。

## Open Questions
1. 游戏示例用 public API 范围——取 public log/scene，不暴露 internal。
2. 树布局单树先。