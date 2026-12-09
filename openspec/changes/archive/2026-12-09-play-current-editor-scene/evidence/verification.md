# 当前场景试玩验收

| Debug 用例 | Vulkan | D3D12 |
|---|---:|---:|
| TestEditorAgentControl，含编辑器操作和游戏窗口 | 通过，47.809 秒 | 通过，44.056 秒 |
| TestReferencedSceneMeshes，quiet 套件 | 通过，1.815 秒 | 通过，1.260 秒 |

在实际 Inspector 将选中实体的 X 从磁盘值 `-0.55` 改成 `-0.75`，直接点击运行。游戏脚本按原 UUID 读到 `-0.75` 和原网格引用，移动副本至 `-0.55` 并选择场景相机。用例回读游戏画面与已知相机的基准逐像素比较，同时核对 SceneView 在试玩前、中、后的像素一致。连续两轮均从未保存值开始，停止后保留实体选择和脏标记，两个根下的场景文件逐字节一致于运行前。

独立窗口用例从干净文档启动，向游戏窗发送 W 并将焦点切回编辑器，核对按下、持有和失焦释放。发送原生关闭消息后游戏窗消失，文档仍为干净状态，再次点击运行后新窗口能接收短按。活动槽已占用时的运行请求保留原游戏画面并产生可见错误。

托管用例注入非有限坐标使快照失败，并传入无窗口宿主使创建游戏窗失败。两次均可重试。用例也覆盖重复启动、重复停止和原活动槽已被其他调用方接替的情况。

## 复跑

在仓库根执行下列 PowerShell 命令。编辑器用例按后端顺序运行，两轮使用同一编辑器服务端口。

```powershell
.\build.bat --config Debug
dotnet run --project Test/GameInputTests -c Debug
$tester = (Resolve-Path out/build/x64-debug/bin/GPUBackendTester.exe).Path
foreach ($backend in 'vulkan','d3d12') {
    $dir = New-Item -ItemType Directory -Force "tmp/verify-play-$backend"
    Push-Location $dir
    try {
        & $tester --test TestEditorAgentControl --backend $backend --headless 10 --report editor.json
        if ($LASTEXITCODE) { throw "编辑器试玩验收失败 $backend" }
        & $tester --suite quiet --test TestReferencedSceneMeshes --backend $backend --headless 10 --report mesh.json
        if ($LASTEXITCODE) { throw "网格回归失败 $backend" }
    } finally { Pop-Location }
}
```
