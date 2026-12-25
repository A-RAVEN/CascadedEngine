# RA-04 执行记录

北京时间 12 月 26 日 01:28 开始，目标 04:55。基线 865ba0b4。ra04_subject 独立审题和 ra04_criteria 判据前审均要求补齐异常、真实 DLL 和逐对象证据。核对原始 CACore/private/CaModuleManager.cpp 中登记数与实例表长度不一致，以及 New 后调用 AddInstance 才写表的异常窗口。采用 v2。GetInstanceName 在 AddFactory 也会被调用，需证明取名故障在创建之后。重复名称命中不是异常。

## 面向测试用例编程专项审查 · 设计

Hardcoding 检查无工厂名称、序号或数量白名单；Test Overfitting 检查多种前缀、空槽、已构造但未链接的后缀；Teaching to the Test 核对公开工厂调用正式管理器且真实 DLL 单独验证；Benchmark Gaming 没有性能目标，禁止删减释放或真实退出工作；Specification Gaming 以原逆注册序和依赖存活判定，借用表不充当所有权；Reward Hacking 逐一核对事件顺序、身份、异常到达和正反退出码，保留首个失败。未引入跨私有接口调用。B02 待 v2 复审。

两人 v2 均通过，严格校验通过。成员槽在取名前接管，吞空指针或覆盖已有槽均不可接受。只有完成链接的 DLL 场景有见证工厂释放义务。双端空图回归只证明注册、链接、提交及退出，依赖访问由逐对象事件另证。旧版首先独立检查虚 AddInstance 已插入后抛错，安全记录错误释放或漏释放，失败即结束本组以免触发旧版未链接越界。

### 修复前

red-build 仅编译新增 CoreTests 与旧 CACore。red.log 中四厂在第二个 AddInstance 基类完成后由派生夹具抛指定异常，原版对槽 3、2、1、0 全部调用释放，含未创建者和未交接指针，identitiesAndDependencies=0，退出 1。未故意运行旧版越界分支。

## 面向测试用例编程专项审查 · 实现（验收前）

- Hardcoding。原调用全由借用工厂指针及空或非空实例组成。无名称、顺序号、数量、模块文件名特判。IOManager_FS 名称与测试数据只在验证侧出现。
- Test Overfitting。遍历真实槽边界，非空对象在取名前接管。前、中、末位置和已插入后异常均走同一释放路径。DLL 字典先占位再构造和 TryInit，登记中断仍持有库。所有权与是否 Link 及是否从查询表移除无关。
- Teaching to the Test。派生管理器只在公开回调插入异常。生产管理器、查找与逆序销毁由原入口执行，未给生产代码、生成物、配置或加载器增加故障分支。动态测试独立链接正式接口，不访问私有状态。
- Benchmark Gaming。无吞吐目标，不跳过实际链接、已取得所有权的释放或 DLL 清理。登记时增加一个空指针，取消按工厂数事后扩展实例表，按真实注册量线性销毁。
- Specification Gaming。保持原主规格逆注册序与已注册依赖存活，验证未链接后缀也释放，直接借用对象不能成为工厂实例。扫描 LinkModules、AddFactory 与动态导出，实际调用均先登记再链接一次。公开注明中断后须销毁管理器。
- Reward Hacking。首轮走查发现空指针若误入夹具 AddInstance，其断言原用 runtime_error 可能被空返回的预期异常捕获。已改成独立 Mismatch，检查异常类型、事件和逐对象身份，补查重复链接及迟到登记拒绝。确认该夹具异常不再能充当生产失败。正常与预期拒绝进程分别判定。保留旧版日志，不把额外夹具断言当作旧版实测。当前专项未决项仅剩实际验证与交付复核。

### 结果

green-build 的 build.bat --offline-fetch --with-tracy --render-fixtures 成功。CoreTests 退出 0，原 26 行 PASSED 保留，新增模块生命周期一行。core.log 有 43 组事件，fault 依次为 0 正常、1 未链接、2 创建抛错、3 返回空、4 取名、5 登记前、6 登记后、7 链接。旧反例改为仅 release1 release0；5 个对象链接中断时释放 4～0，包括未链接后缀。原错误发生于虚接口注入，不推断基类登记必然抛错。

三个 ModuleLifecycleTests 进程均退出 0。真实 IOManager_FS.dll 初始未加载，注册后可见，销毁后 loadedAfter=0。registered 和 interrupted 均零创建、零释放，后者实际在基类登记后抛出。linked 见证对象创建释放各一次，释放时 DLL 仍加载。engine 中真实 GPUBackendTester 在 ThreadManager 登记后以未知后端退出 1，未链接、无转储；双后端 TestEmptyGPUGraph 报告通过，真实 IMGUIContext 和 CSharpHost 链接，呈现成功，Shutdown 返回 0、TryRelease 执行，验证日志未报错。证据见 evidence.zip，同名 json 记录命令及退出。未故意触发真实分配耗尽或重复卸载。待交付复审。

### 交付复审

ra04_delivery 核对 34 份证据和三个引擎产物、生产槽与 DLL 释放边界、前后反例及完整退出回归。复审发现测试手册另有一份旧清单，按实际目录补齐后复核通过。未发现六类红线、漏验或封装回退，支持归档。主审核对原反例、修复和现行启动协议后关闭 B02。此前正常关闭结果仅能证明完整初始化，不再据此推断中断清理正确。
