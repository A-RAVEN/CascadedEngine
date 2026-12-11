# 多库挂载验收

## 复跑

在仓库根目录的 PowerShell 中执行。编辑器用例使用本地 HTTP 和 CEF 调试端口，两种后端依次运行。每次会在 `tmp/shader-editor-*` 下创建独立工程，保留逐次启动的日志、进程结果和保存后的场景。

```powershell
.\build.bat --config Debug
$tester = (Resolve-Path out/build/x64-debug/bin/GPUBackendTester.exe).Path
foreach ($backend in 'vulkan', 'd3d12') {
    & $tester --backend $backend --suite quiet --test TestShaderLibraryMounts --headless 1
    $env:CASCADED_TEST_REVERSE_MOUNTS = '1'
    & $tester --backend $backend --suite quiet --test TestShaderLibraryMounts --headless 1
    Remove-Item Env:CASCADED_TEST_REVERSE_MOUNTS
    python Tools/check_shader_editor.py --backend $backend
}
```

## 观察值

2026-12-11，Windows Debug 完整构建输出 `BUILD SUCCESSFUL`。两个后端均通过 `absent`、`compile-error`、`red`、`fallback`、`corrupt`、`green`、`mixed`、`third` 八次独立编辑器启动，16 个进程退出码均为 0。损坏旧库时 Console 同时显示 `Broken.slang` 的 Slang 错误和旧库的 `SHA-256 mismatch`，资产树仍可查询工程源码，保存后重开保留实体及 shader 引用。

Vulkan、D3D12 的正反挂载顺序、`TestIMGUI`、`TestCSharpScene`、`TestCSharpImporter`、`TestCodeSourceDisplay`、`TestImGuiAssetBrowser` 和 `TestCefWebPanel` 均通过，进程退出码为 0。独立 `TestIMGUI` 使用 `DemoUI`，外部纹理合成中心像素为品红。工程资产浏览器折叠 Shaders 后，可见行实测从 35 行降至 10 行。

| 用例 | 判据 |
| --- | --- |
| 原生双库同帧 | `Red::Raster` 与 `Green::Raster` 各绘制到独立目标。中心像素分别为红、绿，两个计算缓冲区分别为 37、83。交换挂载顺序并重复提交。 |
| 参数隔离 | `Red::Raster` 拒绝同布局的 `Twin::Paint` 和不同布局的 `Green::Paint`。错误的 dispatch 保留绿色缓冲区的 83，后续正确提交继续绘制。 |
| 启动回退 | 在同一工程先编译红色版本，再将场景 shader 改为绿色并破坏 `Broken.slang`。Console 给出源文件、原因和实际挂载摘要，预览纹理和最终合成仍为红色。库和清单的 SHA-256 与失败前逐个比较。 |
| 恢复和第三方库 | 修复后预览、试玩读回绿色。场景保存 `Example::Shaders/SceneColor` 后令 Project 的同名 shader 输出红色，预览及试玩仍读回绿色。混合场景同时检查有效网格与缺失引用的实体诊断。 |
| 独立游戏 | 从省去两个 Editor 产物目录的测试分发目录运行 `TestCSharpScene`，Vulkan、D3D12 的进程均以 0 退出。 |

## 默认工程迁移

项目源码和两个库的模块集合都只移除 `Shaders/Imgui`，两个后端各保留 17 个模块。资产树从 72 行变为 69 行，减少一个工程源文件和两个库下的虚拟模块行。默认展开状态可见 35 行。工程中自己提供的 `Shaders/Imgui.slang` 仍可通过资产详情查询。

| 后端 | 已重新导入的工程库 SHA-256 |
| --- | --- |
| Vulkan | `4d11948fee96abd6dffca9bad0f657a1eb6a592eca92f7fa88df384bf5bc1c95` |
| D3D12 | `2b27843265b5f0b28225edef216663f923ebc062f498aaf435c61562e2d50fd7` |
