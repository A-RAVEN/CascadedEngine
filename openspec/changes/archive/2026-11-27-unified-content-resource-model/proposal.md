# Proposal: unified-content-resource-model

## Why

用户探索（2026-11-26/27，参考 Unity Project 窗口）收敛出统一图景，本 change 一次落地：

1. **统一内容根**：现在 `Scripting/`（C#）与 `CAResources/`（shader/图/模型）是人为按类型拆的两个根，强迫开发者把一个功能的脚本和资源拆两处。Unity 只有一个 Assets/ 根、功能文件夹混放。改为**单一内容根、自由功能文件夹、脚本资源混放**。
2. **一切皆资源（含脚本）**：shader 已是资源（.slang→shLib 注册），C# 却特殊（.cs→dll 是宿主、没进资源表）。让**脚本成为一种资源**（和 shader 同管线：源→编译产物→注册→可浏览）。
3. **引擎/游戏程序集拆分**：现 `Scripting.Managed.dll` 混引擎胶水+用户脚本，hostfxr 一次加载导致「脚本=宿主」不可当资源重载。拆成**引擎程序集**（框架固定）+**游戏程序集**（用户 .cs 编译，=脚本资源），同 Unity（UnityEngine vs Assembly-CSharp）。
4. **Unity 式文件夹树**：资产浏览器从平铺改**源文件文件夹树**（目录派生、文件叶子、可展开），**编译/导入产物隐藏**（shLib/dll/.tex/.mesh 如 Unity Library/）。

## What Changes

- **C# 工程拆分**：`Scripting.Managed` **原样保留为引擎**（含 UserScript 探针——它是引擎代码，不迁）；新增 `Scripting/Game/Cascaded.Game`（GameScripts）编内容根用户 .cs（初始示例 GameEntry），引用引擎，引擎反射加载调 IGameScript（OnEngineReady/OnStart/OnUpdate）。
- **统一内容根**：单一内容根（沿用 `CAResources/` 扩充或新根，design 定），用户 .cs 与 shader/图/模型同根混放；`Scripting/` 用户脚本迁入。
- **扫描器按扩展名扫统一根**：C# 编译扫 .cs、shader 导入扫 .slang、图/模型导入扫 .png/.obj，都扫同一内容根（不再各自写死 Scripting/CAResources）。
- **脚本资源**：游戏程序集编译产物注册为资源（kind=script），源 .cs 可浏览；与 shader→shLib 同构。
- **浏览器文件夹树**：前端从统一 path 派生文件夹树（Unity 双栏或单树，design 定），文件叶子、产物隐藏；条目仍极简 path+kind。

## Capabilities

### New Capabilities
- `unified-content-resource-model`: 统一内容根 + 一切皆资源（含脚本）+ 引擎/游戏程序集拆分 + 扫描器按扩展名 + 脚本资源注册。

### Modified Capabilities
- `editor-asset-browser`: 平铺改源文件夹树（枚举根 CAResources、未知落 file、产物按 kind 隐藏；保留 dock 高/只读）。
- `editor-code-source-display`: C# 源改扫 CAResources 用户 .cs、注册 GameScripts.dll、path 相对 CAResources。
- `csharp-host`: 引擎保留+加载游戏程序集（绝对路径/缺 dll 显式失败）。

## Impact
- **代码**：Scripting 工程拆两 csproj；CSharpHost 加载链；build.py C# 构建两工程；扫描器源根；UserScript 迁游戏工程；前端 assets.ts 树渲染；内容根目录重组。
- **不动**：GPU 绑定面/CodeGen；资源注册表本体；协议 list-assets 形状（path+kind）。

## Non-goals
- **C# 热重载**：本批只做脚本资源身份/注册/浏览，热重载另批（ROADMAP 已记单程序集无热重载）。
- **资产身份重设计（内容哈希/依赖）**：另批。
- **运行时 cook（③）**：阶段 7。
- **自由 dock/多窗**：另批。