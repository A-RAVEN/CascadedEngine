# CascadedEngine 外部独立工程与只读 SDK 快速上手

本目录是一份**自包含、可移动的只读 Engine SDK**，外部游戏工程可放置在磁盘任意独立目录，完全不依赖引擎源码仓库，且 SDK 目录本身在构建、编辑与导出期间**零写入**。

---

## 1. SDK 目录结构

| 路径 | 用途 |
| --- | --- |
| `bin/` | `CascadedEditor.exe`（编辑器 / 工程管理器）、`CascadedPlayer.exe`（独立播放器）、`ShaderLibraryCompiler.exe` 及引擎运行库 |
| `tools/` | `cascaded_project.py`（新建/构建/信息）、`export_standalone.py`（便携导出）、`check_assets.py`（资产结构体检） |
| `sdk/msbuild/` | `Cascaded.Game.props` / `Cascaded.Game.targets`（外部工程 `.csproj` 统一导入） |
| `sdk/managed/` | `Scripting.Managed.dll` 与 `Cascaded.AssetGenerator.dll`（源生成器） |
| `sdk/packages/` | 按需可选包：`Math3D`、`Jolt`、`Audio`、`RuntimeUI`（含托管/原生 DLL 及包默认资源 `resources/`） |
| `sdk/docs/` | 离线接入文档：`SDK-Quickstart.md`、`project-rendering.md`、`RuntimeUI.md` |
| `templates/` | 三套开箱即用工程模板：`empty`、`2d`、`3d` |

---

## 2. 新建、构建、编辑与独立导出

以下示例假设 `$sdk` 指向本 SDK 根目录，`$project` 与 `$export` 为两个新的空目录：

```powershell
# 1. 新建外部工程（可选模板：empty / 2d / 3d；可选包：Math3D,Jolt,Audio,RuntimeUI）
python "$sdk/tools/cascaded_project.py" new "$project" --name MyGame --template 2d --packages RuntimeUI --engine-sdk "$sdk"

# 2. 编译 C# 脚本与双后端工程着色器（产物落工程本地 .cascaded/build/ 与 CAAssets/）
python "$sdk/tools/cascaded_project.py" build "$project" --backend all --engine-sdk "$sdk"

# 3. 校验资产目录规范（CAResources 纯源文件 vs CAAssets 引擎直用资产）
python "$sdk/tools/check_assets.py" --project "$project"

# 4. 在编辑器中打开工程（也支持双击 bin/CascadedEditor.exe 从工程管理器打开）
& "$sdk/bin/CascadedEditor.exe" --project "$project" --backend vulkan

# 5. 导出脱离 SDK 与源码的便携式独立游戏包
python "$sdk/tools/export_standalone.py" --project "$project" --output "$export" --backend all --engine-sdk "$sdk"

# 6. 运行独立播放器（支持 --backend vulkan|d3d12、--width/--height、--headless N、--screenshot out.png）
& "$export/CascadedPlayer.exe" --backend vulkan
& "$export/CascadedPlayer.exe" --backend d3d12
```

---

## 3. 工程目录与资产边界

| 目录 | 存放内容 | 随独立包发布？ |
| --- | --- | --- |
| `EditorProject.json` | 工程清单（v2：`name`、`defaultScene`、`packages`、`gameAssembly`） | 转为 `PlayerManifest.json` |
| `CAResources/` | **纯源文件**：`.cs` 脚本、`.slang` 着色器、`.png`/`.obj`/`.wav` 等 DCC 源文件 | 否（仅开发期） |
| `CAAssets/` | **引擎直用资产**：`.scene`、`.rml`/`.rcss`、`.cue`、编译后的 `.shLib`/`.tex`/`.mesh`/`.aud` | 是（原样随包） |
| `.cascaded/` | 本地编译产物（`.cascaded/build/GameScripts.dll`）与缓存（已加入 `.gitignore`） | 仅复制必要运行库至 `Game/` |

---

## 4. 可选包一览与延伸文档

- **`Math3D`**：3D 向量/四元数/矩阵/相机数学库（`3d` 模板与 `Jolt` 自动启用）。
- **`Jolt`**：基于 JoltPhysics 的 3D 刚体物理与空间查询（自动传递启用 `Math3D`）。
- **`Audio`**：基于 miniaudio 的混音、`.aud`/`.cue` 播放与 3D 空间音效。
- **`RuntimeUI`**：基于 RmlUi 6.0 + FreeType 的保留模式运行时 HUD/菜单与 MVVM 数据绑定；选包新建工程时自动带入默认着色器 `CAResources/Shaders/RuntimeUi.slang`。
  - 详细渲染管线接入见同目录 [`project-rendering.md`](project-rendering.md)
  - 详细中文 HUD、滑块、输入与离屏合成教程见同目录 [`RuntimeUI.md`](RuntimeUI.md)
