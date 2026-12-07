# 场景网格验收 · 2026-12-07

Windows x64 Debug 构建返回 0，输出 `BUILD SUCCESSFUL`；绑定检查通过。GPU 定向用例使用独立进程，每例 90 秒、64 MiB 上限。

| 运行结果 | Vulkan | D3D12 |
| --- | --- | --- |
| TestReferencedSceneMeshes | pass，1935 ms | pass，1122 ms |
| 导入夹具仅保留首面 | 预期 fail，1222 ms | 预期 fail，733 ms |
| 常规 GPU 回归 | 22/22 | 22/22 |
| 其中旧版 TestCSharpScene | pass，652 ms | pass，425 ms |

CoreTests 返回 0，26 行 PASSED。两次首面反例均返回 1，报告为 `wrong pixel: right instance second face`。

## 几何、格式与失败

- 既有 OBJ 导入器经原生扫描管线把四个共享顶点和两个面写入资源根的 `Models/Diamond.mesh`。两个有不同缩放、平移、颜色的实体引用此键，另有一个内联三角形位于画面外。正常帧读数为 `vertices=15 meshReads=1`。
- 在 320×240 的离屏目标中，沿中央水平线按 NDC x 取样。0.2 与 0.6 应为红，−0.66 与 −0.34 应为绿，0.95 应为蓝色背景。初次创建、关闭后从场景文件重开和后续帧均通过相同的五个 RGBA8 精确断言。
- 游戏程序集直接用公开接口保存 v2，检查两种几何来源互斥、加载后重存字节相等、非法保存保留原文件；另验只含内联顶点的 v1 可读、重存仍是 v1。两种字段并存或均缺、空白、根外路径、绝对路径和数值型路径均触发格式错误。
- 指向缺少产物的资源根后，已激活场景仍能绘制；关闭并重新加载同一份 JSON 后，读取明确失败。随后分别换成错误魔数、短一个字节和最后一个索引越界的文件，错误都带实体 UUID 和对应资源键。D3D12 记录包括 `两段载荷合计 120 越界：文件剩余 119 字节` 和 `Index 4278190080 at 5 exceeds vertex range [0, 4)`。四次失败均未增加提交帧数，换回正确路径后计数从 3 加到 4。

## 复跑

从仓库根目录执行，两个后端分别以独立进程运行。

```powershell
.\build.bat --config Debug --no-configure
$tester = '.\out\build\x64-debug\bin\GPUBackendTester.exe'
foreach ($backend in 'vulkan', 'd3d12') {
    & $tester --backend $backend --test TestReferencedSceneMeshes --headless 10 --report "tmp/mesh-$backend.json"
}
# 预期返回 1，并点名第二个面的像素
$env:CASCADED_MESH_FIRST_FACE_ONLY = '1'
try {
    foreach ($backend in 'vulkan', 'd3d12') {
        & $tester --backend $backend --test TestReferencedSceneMeshes --headless 10 --report "tmp/mesh-$backend-red.json"
    }
} finally { Remove-Item Env:CASCADED_MESH_FIRST_FACE_ONLY }
.\out\build\x64-debug\bin\CoreTests.exe
python Tools/run_gpu_regression.py
```
