# Windows 窗口输入验收

## 系统拼音

平台为 Windows 11 10.0.26300 桌面、微软拼音（简体中文，HKL 08040804）、Vulkan、CEF 加速 OSR。测试使用隔离的项目根，加入 `CAResources/中文.txt`，以 `TestEditorImGuiShell` 交互模式打开 `assets.html`。用系统键盘事件输入拼音和选择候选，经 CDP 只读搜索框及实际文件列表。

| 操作 | 停靠 | 拖出后的平台窗口 |
| --- | --- | --- |
| 输入 `zhongwen` | 搜索框显示预编辑，第一候选“中文”在框下 | 候选跟随浮窗内的输入框 |
| 空格选第一候选 | 值为“中文”，只剩 `中文.txt` | 同样只出现一次“中文”，只剩同一文件 |
| 退格 | 值为“中” | 值为“中” |
| 再输入 `ni` 后按 Escape | 恢复“中”，文件重新出现 | 恢复“中”，文件重新出现 |
| 组合 `ni` 时点击 Inspector，再次激活后输入 `wen` 并确认 | — | 旧组合撤销，恢复后值为“中文” |

停靠态另在组合期间点击 Console，再切回资产页签，字段保留此前提交的“中”。

停靠态的输入点为桌面像素 (566,809)。拖出页签后，读数 `shell_windocked_asset=0`，浮窗输入点为 (1473,265)。下图截取各自的输入框及其下方区域。

| 布局 | 组合与系统候选 | 选词后的过滤结果 |
| --- | --- | --- |
| 停靠 | ![停靠候选](dock-compose.png) | ![停靠结果](dock-commit.png) |
| 浮窗 | ![浮窗候选](float-compose.png) | ![浮窗结果](float-commit.png) |

## 绑定

相对 `openspec/specs/editor-imgui-framework/evidence/workspace-style/after.txt` 的 233 项产物，增加、删除均为零。五个文件发生预期变化：`cawindow__IWindow` 的 C++ / C# 表追加按逻辑设备和物理键只读的转换计数，`imgui_display__IImGui` 的两侧布局和 `imgui_display__SceneViewRect.Bindings.cs` 反映两个面板输入计数。其余 228 项哈希相同。当前基线在同目录的 `bindings.txt`。

## 自动验收判据

- 双窗事件按递增序号出队，单次更新内的 W 按下、重复、释放产生按下和释放两条边沿。消费后下一次读取无边沿。面板捕获在内容区外松手时结束，连续取消只生效一次。
- 资产搜索框收到字符后，过滤结果包含 `Models/Diamond.obj` 且排除 `Level.scene`。退格、提交后紧跟组合结束、切换 Console 隐藏页签，再激活并输入首字符均通过窗口入口检测。回归只读 DOM 核对这组新增输入。
- SceneView 在 Inspector 区域松手后停止旋转；拖动时失焦并返回，移动鼠标保持画面，再按右键才能继续旋转。搜索框持有键盘焦点时，滚轮在 SceneView 上仍可缩放，紧随的字符进入搜索框。Inspector 数值控件通过路由接收 Ctrl+A、数字和 Enter。
- 在独立游戏中，按下次数／释放次数／当前持有从短按后的 `1/1/0`，经按住的 `2/1/1`，到释放后的 `2/2/0`。编辑器共存时，按住 W 切到编辑器也得到 `2/2/0`；操作搜索框和 Inspector、切回后收到系统自动重复均保持该状态。新按下和释放后为 `3/3/0`。场景任务核对保留的旧快照含按下及持有，新快照序号更大且记录释放。
- Debug 全量构建输出 `BUILD SUCCESSFUL`。CoreTests 退出码 0。绑定审计 18 个接口、159 个方法，问题数 0。严格校验 86/86 通过。

两个后端共 10 份报告均为 `pass`，各进程退出码及图形验证日志字节数均为 0。耗时取自本轮 JSON 报告。

| 用例 | Vulkan（ms） | D3D12（ms） |
| --- | ---: | ---: |
| `TestCefWebPanel` | 10332 | 15031 |
| `TestDockDropRetarget` | 88 | 85 |
| `TestEditorAgentControl` | 15555 | 26093 |
| `TestEditorImGuiShell` | 11580 | 12761 |
| `TestReferencedSceneMeshes` | 1122 | 835 |

## 游戏会话输入返工

- 窗口适配器保留相同逻辑键盘来源，并为每个桌面目标记录物理键转换计数。读取不会清除输入。会话把桌面键盘的 W 绑定到 `MoveForward`，按更新生成快照，并将同一快照分发给游戏脚本和场景钩子。
- `GameInputTests` 使用来源 17 的按钮 3，无需 HWND、GLFW 或渲染器。经生产动作绑定、快照生成及脚本分发路径，两个独立的 `IGameScript` 实例均读到同一对象上的短按及释放。下一次更新没有边沿，旧快照仍可读。撤销目标、在仍持有时重新激活、释放后再按也分别核对。
- `TestReferencedSceneMeshes` 在 A 中按住 W，卸载 A，执行完整的空场景更新，加载 B 并继续更新。四个阶段逐次核对更新序号、`Held` 和两个边沿，核对游戏窗口身份及实际焦点。释放后，B 的 worker 同时验证 A 中留存的按下快照和 B 中的释放快照。
- `TestEditorAgentControl` 在实际游戏窗口与资产搜索、Inspector 间切换，同一物理键只驱动当前接收目标。CoreTests 另将同一物理键投给两个不同窗口，核对设备来源稳定、窗口身份不同。
- 绑定产物相对首轮输入验收仅更新 `cawindow__IWindow.Bindings.cpp/.cs`。覆盖率检查现在按配对的 `Copy<M>` 识别集合的 Count 入口，普通计数方法也参与对账。

本次返工最终 Debug 全量构建输出 `BUILD SUCCESSFUL`。CoreTests 和 GameInputTests 退出码均为 0。以下为返工后的独立进程报告，八组均为 pass，图形验证日志均为空。

| 用例 | Vulkan（ms） | D3D12（ms） |
| --- | ---: | ---: |
| `TestCSharpScene` | 598 | 531 |
| `TestEditorAgentControl` | 26693 | 38541 |
| `TestReferencedSceneMeshes` | 2301 | 1804 |
| `TestUnifiedContentModel` | 3308 | 5877 |

## 复跑

从仓库根运行 Debug 构建。图形测试分别启动独立进程，使用各自的工作目录和 JSON 报告，串行执行以便释放编辑器服务端口。

```powershell
.\build.bat --config Debug
.\out\build\x64-debug\bin\CoreTests.exe
dotnet run --project Test/GameInputTests -c Debug
$tester = (Resolve-Path .\out\build\x64-debug\bin\GPUBackendTester.exe).Path
$run = Join-Path $PWD ("tmp/input-" + [guid]::NewGuid())
foreach ($test in 'TestEditorAgentControl','TestReferencedSceneMeshes','TestEditorImGuiShell','TestCefWebPanel','TestDockDropRetarget') {
    foreach ($backend in 'vulkan','d3d12') {
        $dir = New-Item -ItemType Directory -Path (Join-Path $run "$test-$backend") -Force
        Push-Location $dir
        try {
            & $tester --test $test --backend $backend --headless 10 --report "$dir/report.json"
            if ($LASTEXITCODE -ne 0) { throw "$test $backend failed" }
        } finally { Pop-Location }
    }
}
python -X utf8 Tools/CodeGen/check_bindable_audit.py
python -X utf8 Tools/CodeGen/check_binding_baseline.py --baseline openspec/changes/archive/2026-12-08-route-window-input/evidence/bindings.txt --product-dir out/build/x64-debug/codegen/bindings
openspec validate --all --strict
```

桌面复跑在隔离测试项目的内容根加入中文夹具，配置 `CASCADED_CEF_PANEL_URL=http://localhost:18491/assets.html` 后用同一测试程序运行 `--test TestEditorImGuiShell --backend vulkan`。测试进程关闭后释放窗口及 CEF 运行库。
