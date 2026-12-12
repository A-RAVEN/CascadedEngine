# 绑定身份与上传验收

2026-12-13，Windows x64 Debug。仓库根目录执行。

```powershell
.\build.bat --config Debug --render-fixtures
python -X utf8 Tools/CodeGen/check_binding_identity.py
python -X utf8 Tools/CodeGen/check_bindings.py --product-dir out/build/x64-debug/codegen/bindings --self-test-exemption
.\out\build\x64-debug\bin\CoreTests.exe
```

修复前用例中，Other、Mixed、Foreign、Missing、WrongType、WrongCopy 六个应拒绝的声明全部 exit 0。带错误虚函数覆盖的 CoreTests 退出 1，报告“ChainAdd 返回另一实例却被当作当前对象”。中间一次对账中，标记出现在声明开头导致独立文本检查漏计一个 SetImage。将方法标记放在 inline 后恢复 161 条对账，没有调整要求的总数。

修复后九个独立生成判定均 PASS，六个应拒绝的声明都以 1 退出，Self、Promise、Liar 生成了地址检查。豁免自检 6 例零问题，CoreTests 退出 0，Bindings native shapes test PASSED。覆盖两次链式调用的顺序和副作用，以及虚函数返回另一对象时的 1011 错误。上传实测见同目录 upload.md。

项目构建输出 BUILD SUCCESSFUL，绑定矩阵 24 行、签名 103 行，耗时 548.4 秒。与原生图修复共用集成构建。CoreTests 有 mimalloc 重定向警告，测试使用系统分配器。托管构建有 WebView2 依赖版本警告。

## Review Log

运行时核对实际地址，避免受虚分派影响。声明不可见时必须显式声明契约。数组复制要求只绑定到带标记的布尔参数，原生直接调用和同步字节窗保持原语义。
