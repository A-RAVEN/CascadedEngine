# 执行记录

2026-12-21 UTC+8。批次基线 50955f3，顺序 A 17:30、B 19:00、C 20:00、GM-01 21:45、D 23:00，23:45 前整批复核。限时不改变验收。

A 前审。a_subject 独立分析可见样本，a_plan 对照工件和判据。采纳计时上限、独立进程与关闭结果核验、读回限制、发行会话及在途保护。序号 87 依据 Probe.cs 及当前已记录的位置相同，不能要求重复写。首个已知失败见本机 out/mat07/large_vk.log 和 event1026.txt。修订见 design.md，待复核。

双方已复核修订，严格校验通过。SetParam 经 Parameter 复制为独立句柄，多父共用 RecordedParameter，旧 Lifetime 终结直调 Release(null,handle) 且不核错误。Host.Shutdown 在 CSharpHost 析构、模块卸载前执行，TryRelease 可能更晚，窗口及后端在 Tick 间可换代。已确认失效入口风险，未取得故障指令地址，不宣称唯一根因。

压力判据补审沿用 out/mat07/v1/vulkan-10000-shared-0-normal-2 的真实外层 0xC0000005。内层通过、105 条、读回 10085549716503950723，外层仍判 crash。历史对照只核验判据。新入口把两个变体限制在副本，由同一程序集运行。模板登记独立租约，终结只入队，Tick 及关闭归还，复用和关闭共享准入屏障。受控交错只用测试宿主和有界屏障。

out/batch7/a-build1.log 的测试别名歧义、缺少 using 已修复。a-build2 和 a-gatebuild 构建成功。普通版双端 check_generated_graph、check_multi_backend_parameters（a-graphs、a-dual），新增终结入队检查后再测 a-graphs2。两端第二个父记录读回 255,37,0,255，回滚 1、关停归还 1、迟到 0，释放错误注入 1 次、同令牌新会话独立归还。受控暂停测试覆盖 capture、replay、return 的准入区间，暂停点用托管凭据，真实快照和回放另测。以 CA_SHADER_LIFETIME_PROBES=ON 重建后在 a-gates 跑 GPUBackendTester --backend vulkan 或 d3d12 --test TestShaderVersions --headless 1 --report report.json。两个首选顺序的原生测试均在真实队列挂起时 pending=true mask=3 alive=true timeout=false，完成后 mask=0，内外均成功。仅原生测试未加载脚本宿主，托管归还用前述真实录图单测。

19:08 补充诊断前审。a_subject 与 a_plan 纠正队列双计、首末帧和 GC 因果混淆，采纳以下方法。

补充诊断限本机构建副本。仅在副本编译的 SnapshotSession 中于同锁计成功登记、有效入队、Drain/Discard/Close 返回成功数、live、returned.Count、quarantine，Tick 开始排空前后、Tick 返回时和关闭前后输出每个会话唯一代次、s_tickCount 和 GC 0/1/2，核对首 Tick 尚未创建和 105 渲染帧映射。每次已静止采样应为登记=已成功释放+live+隔离，待归还为 live 子集。按同一脚本、原退出码及读回判据，Vulkan 1000、105 次两种等待自然运行。另用同构建独立进程在末尾最后一个 Tick 返回后、第一次 Close 前先自然 Drain 后锁外专用诊断触发全代 GC、WaitForPendingFinalizers、Drain，再核计数与相应自然样本，仍有 1500s 进程上限。两者都不参与性能对比，不替代验收。强制 GC 后可回收只能说明推迟归还可被回收及排空，不用进程代数断言某份记录因果，不要求逐帧归零。未见实际归还时查路径，关闭对账与运行期归还分别判断。千对象结果不推断万对象。 记录副本散列、Drain 耗时，日志在锁外，105 次逐帧按 SetParam 对账。正常关闭须 live、队列、隔离归零且登记等于成功。

两人已复核并同意补充口径。a-census 为独立诊断版。原版先将队列探针关闭，build.bat --offline-fetch --with-tracy --render-fixtures 成功（RelWithDebInfo，a-restore.log）。复现命令均自仓库根目录执行，B 为 out/build/x64-relWithDebugInfo，O 为 out/batch7。

- python -B Tools/check_generated_graph.py --build B --results O/a-graphs-final
- python -B Tools/check_multi_backend_parameters.py --results O/a-dual-final
- python -B Tools/check_mesh_pressure.py --build-dir B --results O/a-pressure

Vulkan 的 wait、skip 分别 1365.125、1068.063 秒。与历史 out/mat07/v1/vulkan-10000-shared-1-normal-2 的原等待约 334 秒有明显差距。前后两段全体移动（23～36 和 89～102）构批中位数从 7.095 增至 18.082 秒，跳过等待也从 5.830 增至 14.312 秒。静态帧 8～20 到 73～86 也有增长。原等待的两段移动显式等待中位数仅 4.17 和 4.28 毫秒。单对进程不能从总耗时差推断等待收益或确认根因。已知生成器线性扫描句柄空槽，按对象地址查找错误状态也会扫描全部历史槽位，成功访问也可能新增一槽。C 的审查须分离两种成本并复测，A 的改动限于寿命安全。

O/a-pressure/run-bwpj9izz 中 D3D12 原等待 45.344 秒，跳过 45.813 秒。四进程独立执行，105 次记录和逐次计数通过，同端哈希一致，Shutdown 0、报告 pass、进程退出均为 0。历史关停异常此次未复现，无证据认定原始指令位置或唯一原因。原 A 截止 17:30 已过，修复了 16:10 的编译失败后于 18:33 恢复；19:24 完成压力测试，B 19:00 也已超期。

本机诊断脚本 O/census.py build、O/census.py run matrix 及 O/a-census1.log。两个等待开关下自然过程均为 Tick 2～106 新增各 1000，峰值 3000，登记 105000，正常 Drain 103000，关闭清掉最后 2000。专用进程自然排空再收回 1000，强制 GC 后归还最后 1000。关闭时隔离和存量均零。不能据此外推至万对象或证明性能根因。汇总、对应原始文件的 SHA-256 和关键读数在 evidence.json。正式版复测 a-graphs-final、a-dual-final 均通过。网页补充归还时点，路线图跟进后续。

python -B Tools/check_shader_reload.py --backend vulkan 运行连续 Mesh3D 编辑器，O/a-reload.log 与 tmp/shader-live-vulkan-a0lfrq64，检测热换、未意外落盘、临时工作区释放，返回 0。重载沿用宿主会话由代码及端到端运行交叉核验，未在不同脚本程序集间转交项目对象。双后端热换和摘除的两种顺序另见 a-dual-final。部分初始化及归还失败、重复关停用独立的 SnapshotSession 测试，未故意卸载正在执行的动态库。

独立后审 a_final 查出 CloseSnapshotOwners 异常跳过独立清理。a_subject、a_plan 对补充故障路径前审，按建议用副本内独立会话和失败后成功哨兵、真实 GameScripts、完整清理次序、借用拒绝、字段清空、唯一异常与托管码 4 判定，原版另跑双端录图与重绑，查 Shutdown 0。单故障不推断多故障，离屏保活数为零不证明发生过回调注销。CSharpHost.cpp 在任务桥启动前已有缺少 Shutdown 即 Fatal 的检查，在创建后端绑定前生效，撤销对原生初始化的疑虑。

19:31 修复 Host.Shutdown 以暂存快照错误，在其余独立清理完成后返回 4。副本 O/fault.py 的首版检查器漏识别 ANSI 前缀（a-fault.log），仅剥颜色控制码再运行 check2。a-fault2.log 和 a-fault/check2 中真实 TestGeneratedGraph 内层 pass 外层 0，唯一注入错误 MAT07A_INJECT、失败与后续成功各一次、旧会话均拒绝借用、后端已释放、s_api 与绑定表清空、保活数 0、托管 Shutdown 4 后运行时关闭。正式版补强 check_generated_graph 的托管返回值，a-fix.log 构建成功、a-graphs-fixed 和 a-dual-fixed 原双端检查均过，四份宿主日志 Shutdown 0。原压力、热重载取自修正前，正常释放次序未变，错误分支修复通过真实宿主副本和正常组分别验证。

a_final 后审已复核修复和五份日志散列，支持归档。限单故障路径，离屏场景未实证有窗口回调时的注销。
