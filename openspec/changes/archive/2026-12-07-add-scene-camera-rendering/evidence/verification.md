# 场景相机验收

## 像素判据

`TestReferencedSceneMeshes` 从实际 OBJ 导入一个 CAMH。在游戏相机 A 的坐标系内，红色网格的中心位于 (−0.4, 0.2, −2)，绿色网格位于 (0.8, 0.4, −4)，绿网格尺寸为红网格的两倍。垂直视场角 90°，近远面 1 和 10。相机实体的 Scale 为 (−2, 0, 3)。

| 320 × 240 图上的采样 | 预期 |
| --- | --- |
| (160, 108)，两物体重叠 | 红，交换提交顺序后仍为红 |
| (94, 108)，红色独占区 | 红，将红网格绕 Z 转 90° 后为背景 |
| (217, 108)，绿色独占区 | 绿 |
| (160, 36) 与 (160, 204)，分别对应近面之前、远面之后的几何中心 | 蓝色背景 |
| (160, 108)，移走近物 | 绿 |

实现前的 Vulkan 后端创建 render pass 时始终使用 Clear。首次双后端实测中，Vulkan 在 (160, 108) 读到绿色，红色独占区也被清掉，D3D12 通过。这次失败验证了跨分组的像素判据。修复后，Vulkan 按各附件的 load/store 操作选择 render pass。

## 数据与绑定

含 Camera 写 v3，无 Camera 的内联和网格引用场景分别写 v1、v2。游戏按运行实例选择镜头。

```csharp
var camera = scene.AddEntity("Player camera");
camera.Transform.Position = SceneValues.Vec(0, 1, 5);
camera.Camera = new Camera { VerticalFovDegrees = 60, NearClip = 0.1f, FarClip = 200 };
SceneRuntime.Register(scene);
SceneRuntime.SelectCamera(scene, camera.Id);
```

`SceneParameters` 绑定一份视图缓冲和每个实体的模型矩阵与乘色。CPU 使用 System.Numerics 行向量，在上传边界转置为 Slang 行主序矩阵供 `mul(matrix, position)` 使用。几何缓冲按 CAMH 资源键共享。颜色和深度随第一次提交清理，同一视图后续分组加载两份附件。

两个新增 shader 模块使每个后端的库包含 18 个模块。导入器的整库 SHA-256 验收基线如下。

| 后端 | SHA-256 |
| --- | --- |
| Vulkan | `391f34f25b51c10388bae0b1aec090a9fc28f8d1b82e3fc06ca74176a0f2af36` |
| D3D12 | `cba08579e5d4ff744a246e753b29bb8c47fccf1c6d591f4c0f46aa8e322ab583` |

## 编辑器输入与目标生命周期

离屏用例把目标从 240 × 240 收至 0 × 0，再恢复为 480 × 240。暂停期间提交帧数保持不变，恢复后使用新目标尺寸，共享 CAMH 的累计几何上传数仍为 1。清空可绘制实体会清掉前一帧的像素。重新激活同键的新实例时，旧实例无法控制新实例的镜头。

编辑器专项通过 ImGui 的鼠标事件入口发送右键拖动、中键拖动和滚轮事件。在 SceneView 内开始拖动后移到窗外释放，随后的窗外移动与滚动保持观察视图不变。专项还对照最终合成图与原始纹理里的网格和背景样点。加宽编辑器后，网格像素面积变化须在 5% 以内。测试保存导航后的编辑文档并与导航前逐字节比较，核对选中 UUID、脏状态、游戏像素及每帧的游戏钩子计数。

Vulkan 离屏读回使用渲染图记录的实际纹理布局。SceneView 作为颜色附件被写入后又由 ImGui 采样，读回时需要从着色器读取布局转入复制布局，再恢复原先状态。

## 双后端实跑结果

| 验收入口 | Vulkan | D3D12 |
| --- | --- | --- |
| quiet 套件 | 13/13，可见窗口 0，前台激活 0 | 13/13，可见窗口 0，前台激活 0 |
| 显式窗口模式 TestReferencedSceneMeshes、TestCSharpScene | 通过 | 通过 |
| TestEditorImGuiShell、TestEditorAgentControl | 通过 | 通过 |

Vulkan 的最终 TestEditorAgentControl 验证层日志为 0 字节。一次并发运行占用了编辑器测试端口 18492，随后串行重跑通过。

游戏原始捕获见 [Vulkan 相机 A](scene-camera-vulkan.png)、[相机 B](scene-backCamera-vulkan.png)、[D3D12 相机 A](scene-camera-d3d12.png) 和 [相机 B](scene-backCamera-d3d12.png)。编辑器最终合成图见 [Vulkan](editor-orbit-vulkan.png) 与 [D3D12](editor-orbit-d3d12.png)。同目录的 `sceneview-initial-*.png` 和 `sceneview-zoom-*.png` 为原始 SceneView 纹理。

最终 Debug 集成构建输出 `BUILD SUCCESSFUL`。OpenSpec 严格校验通过。

复跑命令在仓库根执行。

```powershell
.\build.bat --config Debug --no-configure
python Tools/run_gpu_regression.py --timeout 420
$tester = ".\out\build\x64-debug\bin\GPUBackendTester.exe"
foreach ($backend in "vulkan", "d3d12") {
    foreach ($case in "TestReferencedSceneMeshes", "TestCSharpScene", "TestEditorImGuiShell", "TestEditorAgentControl") {
        & $tester --backend $backend --test $case --headless 10
        if ($LASTEXITCODE -ne 0) { throw "$case ($backend) failed" }
    }
}
```
