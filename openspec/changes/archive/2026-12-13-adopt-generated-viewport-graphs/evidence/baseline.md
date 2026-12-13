# 视口工程迁移对照

2026-12-13 最终复测通过 44 项。32 项离屏对照来自 4 个工程 × 2 种用途 × 2 个版本 × 2 个后端，另有 4 项原生回归和 8 项编辑器回归。所有 16 组新旧工程的三帧整图哈希均一致。

## 如何复现

在 Windows 仓库根目录运行。每个工程、用途、版本和后端都会启动独立宿主，避免不同工程的着色器、模块或缓存相互影响。预览和游戏通过实际登记的两种工厂录制到离屏目标，无需可见窗口。

```powershell
.\build.bat --config Debug --render-fixtures
python -X utf8 Tools/check_viewport_graphs.py
```

脚本默认对比同一构建中的 ClearLegacy 与 Clear，检查 TwoPass2D、Mesh3D 和空工程，再运行两项原有回归。可指定 `--backend vulkan --project Mesh3D --purpose preview` 单独定位。日志和报告在 `tmp/viewport-graphs`，按后端、工程、用途和版本命名。

## 基准来源

2026-12-13 使用迁移前的 `c1344b7` 构建，在两个后端分别执行下列旧版测试。两项在 Vulkan 和 D3D12 共四次通过。第一项验证旧显式两遍采样、跳过、异常和尺寸变化，第二项验证 OBJ 导入、共享几何、相机和深度遮挡。

```powershell
foreach ($gpu in 'vulkan','d3d12') {
  foreach ($case in 'TestProjectRenderPipelines','TestReferencedSceneMeshes') {
    .\out\build\x64-debug\bin\GPUBackendTester.exe --suite quiet --backend $gpu --test $case --headless 1 --report "tmp/$gpu-$case.json"
  }
}
```

旧测试没有逐工程选择预览工厂和统计提交的接口。为统一测量条件，在迁移前保留了该构建的 `render-fixtures` 目录。完整对照在同一新版宿主中分别加载旧 DLL 与新 DLL。Clear 单独使用保留旧源码的 ClearLegacy 夹具。若在另一台机器复跑完整对照，可将 `--legacy-fixtures` 指向 `c1344b7` 的构建输出目录 `out/build/x64-debug/render-fixtures`。

```powershell
python -X utf8 Tools/check_viewport_graphs.py --legacy-fixtures tmp/d-baseline-source/render-fixtures
```

## 断言范围

每个工程按 320 × 240、0 × 0、240 × 240、320 × 240 的顺序运行。仅在非零尺寸读回完整 RGBA 图像，计算同一后端的整图哈希并检查恢复原尺寸后的结果。逐帧分别核对工程图执行数、完成帧计数与窗口呈现数。独立上传和宿主空背景清屏不计为工程图。所有离屏用例均要求窗口与呈现数为零。

在 `[viewport-graphs]` 行中，`passes`、`draws`、`indexed` 和 `depth` 从实际原生图读取。深度列统计带深度附件的光栅 Pass 数。非空新版工程在成功回调后仅保留最近一张借用图用于诊断，后续成功帧的 `liveBorrowed` 必须保持为 1。旧版和空工程应为 0。零尺寸不执行工程图，允许保留最近一次成功图。

## 图结构和像素

Vulkan 与 D3D12、预览与游戏两种用途的结构检查均一致。下表为非零尺寸的单帧数据。

| 工程 | 工程图执行 | 光栅 Pass | Draw | 索引 Draw | 带深度附件的 Pass |
| --- | ---: | ---: | ---: | ---: | ---: |
| Clear | 1 | 1 | 0 | 0 | 0 |
| TwoPass2D | 1 | 2 | 2 | 1 | 0 |
| Mesh3D 旧版 | 1 | 3 | 3 | 0 | 3 |
| Mesh3D 新版 | 1 | 1 | 3 | 3 | 1 |
| Empty | 0 | 0 | 0 | 0 | 0 |

同一行的整图哈希在两后端、新旧工程之间均一致。Mesh3D 的预览使用自动适配的编辑器相机，游戏使用场景相机，两者各自与同用途的旧版比较。

| 工程与用途 | 像素检查 | 320 × 240 | 240 × 240 |
| --- | --- | ---: | ---: |
| Clear 两种 | 蓝色背景和中心 | 10941425683806010243 | 1459509780554517891 |
| TwoPass2D 两种 | 绿色背景、蓝色中心 | 2738954744478572675 | 12999378039937169731 |
| Mesh3D 预览 | 灰色背景、红绿实例 | 4808192812169888431 | 4049307611125120967 |
| Mesh3D 游戏 | 蓝色背景、红绿实例 | 8892672478210364947 | 1576378931916050171 |
| Empty 两种 | 不透明黑色背景和中心 | 7506888735744058243 | 6395766269533301635 |

深度测试由 `TestReferencedSceneMeshes` 进一步验证。相机正视时，交换物体提交顺序后重叠区域仍呈红色。移动近处物体后同一位置可见绿色，恢复后再次呈红色。该测试还要求多个实例共享一次几何上传和一次网格读取。

## 编辑器兼容回归

以下用例会创建编辑器窗口，本次在独立的非活动 Windows 桌面运行。按顺序执行，避免两个编辑器同时监听本机端口 18492。

```powershell
foreach ($gpu in 'vulkan','d3d12') {
  python -X utf8 Tools/check_project_viewports.py --backend $gpu
  .\out\build\x64-debug\bin\GPUBackendTester.exe --backend $gpu --test TestEditorAgentControl --headless 10 --report "tmp/$gpu-mesh-editor.json"
}
```

- `check_project_viewports.py` 先打开无渲染登记的工程，验证编辑器和试玩的空背景及 WebView，再加载旧版两遍采样夹具。跨视口提交必须被拒绝，预览继续显示蓝色。试玩中编译的新版本延迟到停止试玩才切换为红色。注册冲突时释放失败候选并保持红色，随后移除登记恢复空背景。
- 独立的 `TestEditorAgentControl` 运行 Mesh3D 编辑器路径，覆盖真实导入、预览、相机、场景切换与试玩，两端均通过。

## 失败诊断

首次并行启动两个编辑器时，Vulkan 旧版空项目遇到 `E_AGENTCONTROL_TIMEOUT`，等待服务进入 running 超时。串行复跑恢复正常。首次 D3D12 空工程报告通过但日志缺少帧读数，脚本按失败处理。测试启动时会清理工作目录中的旧日志，脚本已改用每进程独立临时工作目录，复跑取得完整读数。若图结构或像素不符合预期，先查同名 JSON 的错误字段，再在日志中定位 `probe=project-output` 的用途、尺寸、执行次数与借用图数，最后对照 `[viewport-graphs]` 中的整图哈希。
