# 面06：`CAResources/` 现状、`Scripting/` 目录 —— 本面未发现 blocking

攻击面：⑥ 工件点名「`CAResources/` 扩充为内容根」「Shaders/Images/Models 现有」「`Scripting/` 的用户脚本迁入」是否真实。时点：2026-11-27 00:19 前后。只读。

## 一、目录与计数读数

```powershell
Get-ChildItem 'CAResources' -Force | Select-Object Mode,Name
# d----- Images
# d----- Models
# d----- Shaders

Get-ChildItem 'CAResources' -Recurse -File | Measure-Object          # 28 个文件
foreach($e in @('*.cs','*.slang','*.png','*.obj','*.shLib','*.tex','*.mesh')){
  (Get-ChildItem 'CAResources' -Recurse -File -Filter $e | Measure-Object).Count
}
# *.cs   = 0
# *.slang= 16
# *.png  = 2
# *.obj  = 0
# *.shLib= 0
# *.tex  = 0
# *.mesh = 0

Get-ChildItem 'Scripting' -Force | Select-Object Mode,Name
# d----- Managed
(Get-ChildItem 'Scripting' -Recurse -File -Filter *.cs | Where-Object { $_.FullName -notmatch '\\obj\\|\\bin\\' } | Measure-Object).Count
# 38
```

`CAResources/` 实际文件（28 个）分组：`Images/` 3 个（`MonValley_A_LookoutPoint_2k.hdr`、`test.png`、`vulkanlogo.png`）、`Models/` 1 个（`VikingRoom.fbx`）、`Shaders/` 24 个（16 个 `.slang` + 4 个 `.hlsl` + 4 个 `.hslang`）。工件说「Shaders/Images/Models 现有」——三目录都在，成立。

## 二、结论

- 「单一内容根＝`CAResources/`（扩充为内容根，不新造目录）」——目录真实存在，且**当前 0 个 `.cs`**，符合「用户 .cs 是要新增进来的」状态。
- 「`Scripting/` 的用户脚本迁入」——`Scripting/` 只有 `Managed` 一个子目录，用户脚本文件就是 `Scripting/Managed/UserScript.cs`；迁移对象真实存在（但它在引擎工程目录内，迁移会牵动 34 处引擎引用，见 `主张-存在-002.json`）。
- 本面未发现 blocking。

## 三、附注（不构成阻断，但影响验收夹具）

1. **`Models/` 里唯一的模型是 `.fbx`，不是 `.obj`**：`CAResources/Models` 下 `.obj` 计数 **0**、`.fbx` 计数 **1**。工件（design D3、spec、tasks 2.1）点名模型导入扫 `*.obj`，而 `.obj` 扫描器是真实存在的（`Scripting/Managed/Assets/Importers/ObjMeshImporter.cs` 逐字 `internal override string SourceExtension => ".obj";`），只是内容根里**一个 `.obj` 实例都没有**。结论：`.obj` 这条路在真实内容上不可演示，验收必须自造夹具（tasks 5.1 的「功能文件夹混放」要放进自造 `.obj`），不能拿 `Models/` 现有文件当 `.obj` 证据；`.fbx` 没有任何扫描器（全仓 `*.fbx` 在导入器里 0 命中），工件也没承诺支持它。
2. **`kind` 的现状**：`CAResources` 里 `.slang` / `.png` 由各自导入器产出 shLib / `.tex`（产物不进内容根）；浏览器当前只显 ② 产物（`.tex`/`.mesh`/shLib）+ 源条目（`shader-source`/`csharp-source`），与 design「平铺 path+kind」一致。路径基准的双基准也真实存在（`Scripting/Managed/Editor/EditorProtocol.cs` 逐字注释「源条目的 path 基准是工程根（数据型是资源根）」），design D6 要删的就是它。
