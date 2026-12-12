# 统一调用描述验收

## 基准与反例

基于 2424ec0 的 Debug 产物，按相对路径和 SHA-256 保存 233 份原生桥、托管声明、编码头、正反向接口和登记表产物，见同目录 baseline.txt。基准测试在本次变更的提交上执行。以后若修改 ABI，应重新选择配套的基准。

从仓库根目录执行以下命令。归档前将 $change 改为活动目录。

```powershell
$change = 'openspec/changes/archive/2026-12-13-refactor-codegen-binding-model'
$env:PYTHONUTF8 = '1'
.\build.bat --config Debug --render-fixtures
python Tools/CodeGen/check_binding_model.py --product-dir out/build/x64-debug/codegen/bindings --self-test --baseline "$change/evidence/baseline.txt"
python Tools/CodeGen/check_binding_model.py --fixture out/build/x64-debug/bin/CodeGen.exe
python Tools/CodeGen/check_binding_publication.py
out/build/x64-debug/bin/CoreTests.exe
```

- 迁移前把 Count 别名作为结构体时出现“Probe::Count 找不到类型定义”，禁用分支的 CA_BIND(9) 也会导致“拒绝 Disabled”。现在既能解析 Count 为 int，又能选中两个已标记的同名类，忽略无标记的第三个类。枚举表达式、默认参数、排除理由均通过。
- 独立读取实际函数表和委托类型。删除重载的描述时准确拒绝 IBindNativeShape 的 Overloaded_2。正常结果为 52 个接口，209 条正向、18 条反向、4 条模板声明及 19 条显式排除。原有 233 份文件逐字节一致。
- 旧发布流程在第二个头的语法错误后已经改写 First 两个文件。现在 Second.inc 第 1 行第 11 列的 expected parameter declarator、校验失败、切换失败均保留全部旧产物和指纹。修复后，全量与增量生成相同，损坏的产物触发修复。

## 复核

检查了方法向量扩展时机、反向回调与一对多关联、排除及注入来源、登记片段和失败回滚。模板展开后再建索引。原生函数指针与托管委托共享槽描述，记录字段仍复用现有序列化类型登记。构建命中缓存仍执行独立检查。目录切换使用同卷重命名与回滚，沿用仓库的单构建进程约定。

## 运行验证

Debug 构建 BUILD SUCCESSFUL，CoreTests 退出 0。以下五项在 Vulkan 和 D3D12 共 10/10 通过。采样用例两端均拒绝 4/4 非复制请求，GC 后像素符合预期。测试在独立桌面运行，复跑时窗口用例会创建窗口。

```powershell
foreach ($gpu in 'vulkan','d3d12') {
    foreach ($case in 'TestScriptHost','TestCSharpWindow','TestCSharpWindowCallbacks','TestReverseVoidCallback','TestCSharpTextureSampling') {
        $opts = @()
        if ($case -eq 'TestScriptHost') { $opts = @('--suite','quiet') }
        & .\out\build\x64-debug\bin\GPUBackendTester.exe --backend $gpu --test $case --headless 4 --report "tmp/$gpu-$case.json" @opts
        if ($LASTEXITCODE) { throw "$gpu $case" }
    }
}
```
