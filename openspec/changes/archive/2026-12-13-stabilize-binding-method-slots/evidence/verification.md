# 方法槽与加载验证

## 迁移与复跑

用 7d82710 的 Debug 构建产物作 A2 对照。首次导入在没有方法锁的迁移工作区运行 `build.bat --config Debug --import-methods`，读取上次验证后的真实接口表，核对成功标记与内容，拒绝覆盖已有锁。新检出的仓库已经有锁，无需再次导入。保留 A2 的绑定目录和运行目录以便复跑以下命令。快照目录应使用尚不存在的路径。

```powershell
$env:PYTHONUTF8 = '1'
python Tools/CodeGen/check_binding_upgrade.py --bin tmp/abi12-original/bin --snapshot tmp/abi12-a2
.\build.bat --config Debug --render-fixtures
python Tools/CodeGen/check_binding_slots.py --baseline tmp/abi-a3-before
python Tools/CodeGen/check_binding_fingerprint.py
python Tools/CodeGen/check_binding_upgrade.py --handshake
python Tools/CodeGen/check_binding_upgrade.py --baseline tmp/abi12-a2
python Tools/check_csharp_host_readme.py --product-dir out/build/x64-debug/codegen/bindings
python Tools/CodeGen/check_binding_model.py --product-dir out/build/x64-debug/codegen/bindings --self-test
python Tools/CodeGen/check_binding_publication.py
out/build/x64-debug/bin/CoreTests.exe
```

其中 tmp/abi12-original/bin 为 A2 的 bin 副本，tmp/abi-a3-before 为 A2 的 codegen/bindings 副本。单独运行 check_binding_slots.py 可在没有旧版产物时验证临时声明的增删、重排与只读策略。

## 红态与修复

- 未读方法锁时，交换 Set(int) 和 Set(float) 会让首槽类型变化。按签名排表后第一次全量核对仍报告“名字集合相同但顺序不同”，原因是 extern 导出声明仍按头文件遍历。现在会先排方法，再建调用索引和发射各层。绑定失败立即停止，避免用保留下来的旧产品继续编译新宿主。
- 交换真实夹具两个重载的声明后，编译期核对导出函数类型和 160、168 两个偏移。通过 GetApi 取得函数表后分别调用，返回 11、15，两个原生计数各增加一次。GetPassIndices 仍占 120、128 两个位置，分别对应取长度和复制。审核自返回规范时保留了 A1 的完整类型、当前对象身份、显式契约和运行期地址检查。
- 增加 Set(double) 时普通生成拒绝未登记签名。显式更新追加 Set_3，删除原有重载后旧位置填空，再使用退休签名、重复签名均失败。用同一套规则测试反向 Notify(int) 变为 Notify(float)，修复了新槽名为 Notify_2 却仍查找 Notify 的错误。新回调公开名称仍是 Notify，真实 Reserved_Active 回调也不会被误判为退休。
- 交换托管镜像的两个等宽字段或修改物理表初始化版本，初版散列不变。加入实际初始化版本与托管布局后，正反向版本、镜像、偏移、约定、登记号、记录编解码、签名及参数方向的变异均可识别。参数名、默认值、声明顺序和源码路径变化不影响指纹。

## 复核

以旧表为基准，逐项核对 502 个正向表成员、32 个反向回调成员及物理偏移，共 52 个接口。宿主 17 个和夹具 7 个登记编号均不变。接口编号锁无差异。方法锁 SHA-256 为 26bdd0ab360225c55a7ac062366f402dc018779397ee750fba9193085c1cac68（LF）。签名指纹为兼容性检查，不能代替对二进制来源的信任。诊断表是原生静态数据。版本、大小通过后才能读取新字段，指纹通过后才能进入托管绑定。

## 实测结果

Debug 全量构建 BUILD SUCCESSFUL，CoreTests 返回 0，GetApi 错误版本、错误大小、拒绝时的缓冲区保护、原生重载副作用和反向投影均通过。接口清单、实际函数表和委托、临时发布、宿主说明核对均通过。复用 A2 的五项双后端用例，在最终构建上 10/10 通过。网页在 320、375、768、805、1280 像素宽度均无水平溢出，链接为页内导航。

指纹检查 20 项通过。以下为隔离目录里的 TestScriptHost 结果。成功用例同时检查 JSON，拒绝用例检查退出码、具体错误及启动日志。

| 场景 | 结果 |
| --- | --- |
| ABI 12 宿主和程序集 | 成功，退出 0 |
| 成套升级至 ABI 13 | 成功，退出 0 |
| 新宿主加载旧程序集 | 退出 3，版本 13，期望 12 |
| 旧宿主加载新程序集 | 退出 3，版本 12，期望 13 |
| 成套回退至 ABI 12 | 成功，退出 0 |
| Debug 故意改为 14 | 退出 3，期望 13 |
| 同版本短表且指纹为零 | 退出 3，报告 56 与 80 字节，先拒绝大小 |
| 缺失指纹 | 退出 3，收到零指纹，期望 0x37C024D2E06B6828 |
| 同为 80 字节，将整数参数改为同宽浮点后重算原生指纹 | 退出 3，整体 0x92316E0EAC0BBFA5，期望 0x37C024D2E06B6828。定位 cawindow::IWindow 的 0xA2A79439F15886B6，期望 0xC808A810C960C7B9 |
`build.bat --config Debug --update-methods` 重新发现 52 个接口、534 个位置。已重排声明的真实头执行显式更新后，锁文件的 SHA-256 与更新前一致。
