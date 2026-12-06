# 任务调度回归验收

## 修前结果

在同机 Debug 模块上运行 `python Tools/check_task_scheduler.py --timeout 5`。入口按用例创建子进程，超时后回收本次进程。以下读数取自本机 `tmp/task-scheduler-red.log`。

| 用例 | 观测 |
| --- | --- |
| common、event-early、nested | 普通队列、先收到信号再满足依赖、嵌套图内的并行任务均通过。 |
| dedicated | 仅绑定 worker 4。进入等待后 5 秒超时，未观测到任务体执行。 |
| external | 主线程 ID 29492，外部等待线程 ID 32728，任务在 32728 上执行一次。 |
| handoff | 主线程创建调度器，主线程 ID 24768，等待和执行线程均为 61572。 |
| event-late、event-frame | 第一次匹配信号之前，任务已执行 1 次。在较新帧复用事件名同样提前执行。 |
| batches | 第二批已运行、第一批仍被同步门挡住；进入等待后记录 Release Invalid Node 并超时。 |
| mixed | 混合显式、隐式提交的用例异常退出，进程退出码 3221225477。 |

其中 batches 和 mixed 是本次新增实测，将提案中的跨批风险确认为可复现故障。

## 共享队列唤醒

首轮修复通过单轮测试，随后重复运行 batches 出现超时。固定第一批占用 worker 1，再向通用队列提交第二批，修正队列编号映射后的轮转策略仍然只唤醒 worker 1，第二批一直没有运行。独立子进程再次超时，最后阶段为 `first batch holds worker 1, submitting to the common queue`。队列从空变为非空时改为通知该队列的全部注册成员，后续入队共享这次通知。

## 修后结果

- Debug 两个入口 `python build.py --config Debug` 与 `build.bat --config Debug` 均返回 0，日志为 `tmp/task-scheduler-debug-build.log`、`tmp/task-scheduler-bat-debug.log`。后者采用最终共享队列唤醒修复。
- `python Tools/check_task_scheduler.py` 共 11 项通过。另以独立子进程连续运行 12 轮，132 次全部通过。一次 external 读数为主线程 33924、等待线程 40488、执行线程 33924；handoff 读数为主线程 15364、等待线程 17160、执行线程 15364。两个用例的执行计数均为一。
- 首次匹配信号之前的执行计数为 0，放行后为 1。两批提交读数为 `first=1 second=1 first_done_on_return=1`。跨批依赖用例先按显式提交顺序执行两个前置，之后由调度器析构提交后继，顺序读数为 21 → 213。
- CoreTests 返回 0，26 项 PASSED。默认双后端回归各 22/22，包含 TestIOErrorChannel、TestCSharpTriangle 和 TestCSharpScene。两份逐项报告在本机 `tmp/gpu-regression-cq_46zzl/{vulkan,d3d12}/results.json`。

## Windows 构建入口

旧 `build.bat` 的首次试运行选中了 VS 18，生成缓存仍引用已不存在的 14.50 链接器。保留旧 CMake 缓存备份并使用项目默认的 VS2022 重新配置。批处理转调项目已有的 `build.py`，透传参数和退出码，默认预设为 RelWithDebInfo。

重新构建默认预设还发现两处配置问题。CSharpHost 为相同的 nethost DLL 和导入库分别设置了 Debug、Release 属性，RelWithDebInfo 生成了 `nethost-NOTFOUND`；改为通用导入属性后，Debug 重配核对为 `ninja: no work to do`。GPUBackendTester 的 Main.cpp 在优化编译时触发 MSVC C1128，给该翻译单元的非 Debug 配置启用 `/bigobj`。

默认预设此前还保留了 10 月生成的无命名空间文件 `IWindow.Bindings.cs` 和 `IWindow.Bindings.cpp`。与当前 Debug 生成清单对照，只有这两个文件多出，导致托管编译报 CS0104。已将两份旧生成物移到本机 `tmp/task-scheduler-old-window-bindings/` 备查。

最终不带参数运行 `build.bat`，RelWithDebInfo 的原生、托管和编辑器前端均构建成功，进程返回 0，终行 BUILD SUCCESSFUL（本机 `tmp/task-scheduler-default-clean.log`）。对该预设另跑调度用例 11/11。最终 Debug 产物的重复验收结果见 `tmp/task-scheduler-repeat-final.log`（132 次 PASS）。
