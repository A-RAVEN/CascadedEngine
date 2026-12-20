# 执行记录

基线 da83b82，目标 12-20 22:45（北京时间）。本地证据目录 out/mat/2/。

## 前审

m2plan 指出候选初始化期间 GameAssembly.Instance 仍指向旧版本，m2criteria 指出同型名跨程序集转型失败会掩盖过期域，二者均指出原有缓存值不能当作句柄访问证据。已补设计 4～6 和任务 1.3、2.2～2.3。闭合类型约束在本项直接验证，World 实查留给已立项 MAT-03，避免将默认脚本重载夹具额外绑定可选 ECS。复核原生注册表后增加同一键原生持有旧对象的回归，排除仅凭旧对象存活判有效。

双方复核通过，openspec validate add-scoped-asset-handles --strict 通过。选用失败候选事务释放、直接原生门面重建的反例，正常保存仍在原始未落盘断言之后。

## 首版实施记录

AssetScope 绑定当前初始化或活动版本、域号和弱登记。候选准备未完成与退役期间拒绝取用。通过宿主 IResourceRegistry.MatchesResource 核对当前代理，同路径已释放但被旧事务保留的对象也不能再解析。未修改 GeneralResources 或 ECS 包。夹具复用原有命令数，在独立路径检验保存、释放、缺失、同键重建和显式加载。网页手册补上生命周期示例。

首次构建在接口审计处中止，logs/build.log 记录审计失败，经单独运行审计工具发现缺登记核对方法的审计行，补齐 CodeGen 实际读取的 bindable-audit.md 后，python -B Tools/CodeGen/check_bindable_audit.py 退出 0，18 个接口 179 项方法均对账。下一步检查 --update-methods 及重建结果并运行宿主。

## 首版验收（仅覆盖不同对象替换）

- build.bat --update-methods 返回 0，logs/methods.log。方法锁只追加 MatchesResource 160。build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 返回 0，logs/rebuild.log 含 BUILD SUCCESSFUL，托管侧未引入 ECS。
- 在 reload1 目录设置 CASCADED_RELOAD_ACCEPTANCE=1，执行本轮 x64-relWithDebugInfo/bin/GPUBackendTester.exe --test TestEditorAgentControl --backend vulkan --headless 10 --report report.json。退出 0，reload1/report.json 唯一测试通过（113062 ms）。logs/reload1.log 保留启动和关闭记录，CEF 报 Hyper-V 计数器不可用，未影响本项。
- reload1/test_output/TestEditorAgentControl.log 含 Asset scopes: 101,detached / 73,restored / shared,isolated,replaced,retired 和 retained document: 15,1,73,False,0。原生断言包含重开 13。此项仅证明资产与脚本生命周期，真实 ECS 筛选由 MAT-03 负责。

## 复审修复

m2post 发现原生同对象重挂会复活旧句柄。复查 ResourceManagingSystem 的公开 GetResource、ReleaseResource、RegisterResource 确认可达，暂停归档。补充 design「同一对象再次登记」、规格和任务 2.6，m2plan 与 m2criteria 再审通过，严格校验通过。修订后 ResourceRegistration 取代尚未提交的临时 MatchesResource，原方法锁从本轮之前版本重新生成。GeneralResources 仅扩展通用登记记录，利用插入锁分配代次，失败事务恢复记录。脚本在版本 12 的 check 入口验证重挂后新旧句柄，保留原有工厂及保存加载验证。

## 修复后重新验收

- python -B Tools/CodeGen/check_bindable_audit.py、build.bat --update-methods、build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 均退出 0，见 logs/audit2.log、methods2.log、build2.log。方法锁相比基线仅追加 ResourceRegistration（偏移 160）。
- 以 GPUBackendTester.exe --test <用例> --backend <后端> --headless 10 --report report.json 各自独立运行。TestGeneratedAssetCodecsvulkan2、TestCSharpAssetsvulkan2、TestCSharpAssetsd3d122 中报告各自通过且退出 0。
- 同前环境及参数复跑 TestEditorAgentControl，reload2/report.json 唯一 pass，104271 ms，退出 0。reload2/test_output/TestEditorAgentControl.log 记录同对象重新登记 14 → 19，101,detached / 73,restored / shared,isolated,replaced,retired 及 15,1,73,False,0。原对象与新登记能够重新取得，旧句柄在重新获取前后均不可用。

m2post 复核最终差异、同代理重挂、两端回归以及脚本重载和回收原始日志后支持归档。按意见统一设计第 5 条术语。结论限于资产所有者串行访问，不扩展至并发释放。
