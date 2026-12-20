# 执行记录

基线 b64d60c，目标 12-20 22:00（北京时间）。本地证据目录 out/mat/1/。

## 前审与修订

m1plan 先按公开 API 独立解释为精确类型的存活实体交集，指出静态回调无法捕获世界，已改 design 第 3 条。m1criteria 指出仅嵌在旧 Read 内会掩盖深度遗漏，重复 Add 的失败也不能证明保护。核对 World.TryApplyQueryResults 确有写入口，已将双方的空池、错位、完整身份、默认可选值和异常分层对照写入 tasks 2.1～2.3。保留原有两项回归和构建门槛。

两位前审者复核修订均同意冻结。openspec validate extend-ecs-read-queries --strict 通过。

## 实施与验收

新增两种委托、同名重载及内部池的只读槽位视图。每次只扫描最小池，按槽位取得全部组件，双项与写回代码未动。更新包用法和核心控制台入口。

- build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 返回 0，logs/build.log 含 BUILD SUCCESSFUL。
- 默认 dotnet run --project Test/EcsCore -c Release 通过。Test/EcsGame 首次退出 1，logs/EcsGame.log 显示默认 Debug 旧绑定缺 CreateRecordingGraph、Snapshot。按 Scripting.Managed.csproj 将 CascadedBindingDir 指向本轮 out/build/x64-relWithDebugInfo/codegen/bindings，未改断言。
- 再执行 dotnet run --project Test/EcsCore -c Release 和 dotnet run --project Test/EcsGame -c Release 均退出 0。logs/EcsCore-live.log 记录 6 ECS core tests passed，logs/EcsGame-live.log 记录 ECS_GAME_TESTS PASS。后者有既有 WindowsBase 警告。

## 交付复审

m1post 核对基线、未跟踪测试、完整日志与调用入口，确认最小池、参数顺序、异常恢复、旧路径及独立字典对照，支持归档。退出码由主执行进程记录，审查者核实原始标记。同步 managed-ecs 两项新增要求。
