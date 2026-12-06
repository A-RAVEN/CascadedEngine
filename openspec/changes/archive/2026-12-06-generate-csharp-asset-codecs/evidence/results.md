# C# 资产生成器验收

环境为 Windows x64、VS 2022、.NET SDK 11.0.100。游戏和引擎程序集目标为 net8.0，Roslyn 分析器目标为 netstandard2.0。模型显示配置来自真实内容目录，编进 GameScripts.dll。[资源声明](../../../../../CAResources/Game/ModelDisplay.cs) · [游戏侧验收](../../../../../CAResources/Game/AssetCodecAcceptance.cs)

## 编译、字段与类型身份

- `python Tools/check_asset_codecs.py` 通过。重复 ID、空白 ID、版本零、不可构造类型、嵌套 Action 字段和循环类型这六个独立构建均因 CAAS001 失败。诊断报告文件、行列及资源或成员，例如 `Payload.Callback`。改回合法数据后可构建。
- 关闭测试进程的默认 JSON 反射序列化。用手写的乱序 JSON 验证生成的 Reader，用 JsonDocument 独立检查 Writer 的字段和值。包含 ulong.MaxValue、浮点、null、嵌套结构、空数组和列表。
- 首次构建以 Sample 写文件，再将 CLR 类型改名为 Renamed 并重编，在独立进程中读回旧文件。另覆盖资源类型嵌套在 partial 类中的构建。检查生成源码有强类型访问和模块登记入口，运行期依赖清单中没有 Roslyn 或生成器。[复跑脚本](../../../../../Tools/check_asset_codecs.py)

## 引擎内验收

| 独立进程用例 | Vulkan | D3D12 |
| --- | --- | --- |
| TestGeneratedAssetCodecs | 通过，371 ms | 通过，571 ms |
| TestCSharpAssets | 通过，377 ms | 通过，422 ms |
| TestIOErrorChannel | 通过，23 ms | 通过，8 ms |
| TestScopedScriptTasks | 通过，386 ms | 通过，198 ms |

用例时长来自 JSON 报告，包括宿主启动后的测试工作。各进程超时 75 秒、输出上限 64 MiB。两后端的定向验收日志均包含 `Asset codecs verified disk, worker, failure preservation and legacy bytes`。常规回归另跑 `python Tools/run_gpu_regression.py`，Vulkan 22/22、D3D12 22/22。`CoreTests.exe` 返回 0，覆盖既有原生生成序列化和 TResource 批式往返。

游戏脚本在 worker 上读取独立夹具，从正常资产库入口创建资源、SaveAll、释放、重新加载，再逐项核对。第二个描述尝试占用已有 ID 时收到错误，旧登记仍可使用。对同路径分别注入未知 ID、未知版本、重复键、缺字段、错误类型、截断和尾随垃圾。每次失败均核对异常中的路径、旧条目存在，以及用旧条目重新保存后的内容。CATX v1 的单像素和 CAMH v1 的空网格均由人工固定字节输入并逐字节比对输出；既有 TestCSharpAssets 另行验证非空网格。

## 整文件回写的两条回归

第一次宿主验收发现较短 JSON 保存后仍有旧尾部，解析器在新 JSON 结束处报错。改为整文件替换后，既有 TestCSharpAssets 抓出了另一条失败路径：托管 Serialize 抛错时未提交写入，外层空批却清空了预置的四个 0x5A。最终实现由序列化器显式提交完整内容，外层只刷新已排队写入。两种后端都核对了长标签改短后的文件长度及重载、失败后原字节保留、显式空内容覆盖、同一批多次提交和局部更新后其余字节保留。

## 最终构建

`build.bat --config Debug` 返回 0，输出 BUILD SUCCESSFUL，绑定检查通过。最终产物包含 GPUBackendTester、Scripting.Managed.dll 和 GameScripts.dll。

## 复跑

从仓库根目录执行。定向用例需各自启动独立进程。

```powershell
.\build.bat --config Debug
python Tools/check_asset_codecs.py
.\out\build\x64-debug\bin\CoreTests.exe
$tester = '.\out\build\x64-debug\bin\GPUBackendTester.exe'
foreach ($backend in 'vulkan', 'd3d12') {
    foreach ($case in 'TestGeneratedAssetCodecs', 'TestCSharpAssets', 'TestIOErrorChannel', 'TestScopedScriptTasks') {
        & $tester --test $case --backend $backend --headless 10 --report "tmp/$case-$backend.json"
        if ($LASTEXITCODE) { throw "$case ($backend) failed" }
    }
}
python Tools/run_gpu_regression.py
```
