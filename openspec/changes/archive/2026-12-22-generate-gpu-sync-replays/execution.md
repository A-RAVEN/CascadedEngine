# GS-04 生成、重放与缩减

基线 d498a80d。2026-12-23 01:28（UTC+8）进入本项，目标 08:00。批次整体复核目标 08:45。

## 输入和判定

gs4subject 独立核实输入含义，指出中间两字互换能绕过首尾与总和，删掉一步后重新计算增量也会换题。gs4criteria 指出只存随机种子不足以重放，必须限定资源、子进程与缩减预算，确认实际物理条件并区分工具故障。采纳完整数值操作、逐字原件、稳定签名、单独的合成损坏副本。二人复核冻结节通过。小核每组一个 uint，别名核每组 64 个。上限、生成参数与单代读写语义见同目录设计。

每个程序目录保留 program.json、实际传给夹具的 program.txt、environment.json、expected.json、命令和外层结果 gpu.json、内层 gpu 报告、原始日志及同步跟踪、outcome.json。小缓冲保存完整字，别名保存每字原始文本，预期由操作公式逐字重算并留小端摘要。CPU 模型跟踪每个槽代中已定义的 uint，原生夹具也先验证所有步骤再创建图。提交验证将每次命令、对象、槽代、绑定、成功信号和访问顺序关联。能力取当前图的实际设备标识和队列，进程内临时地址变化不作失败依据，真实相对区间改变必须单列。

首轮 s4b 发现 Vulkan 日志的 ANSI 控制字符影响行首解析，D3D12 跨队访问可经 NO_ACCESS 双端交接。保留原始输入，修正判定后用原日志复核。s4c 初次完整运行中，16 个原例均通过，D3D12 join 和 split 重放时相同层的两侧区间互换，标为 conditions-changed。gs4subject 和 gs4criteria 复核后只在 D3D12 测试候选中固定同层次序。没有将偏移变化改判通过。另将屏障范围校验扩至对象全长，退休必须匹配对应完成点身份，提交判错独立于输出。

## 交付复审与校准

gs4delivery 在 s4d 的 16 次原例、16 次重放和集成记录中确认了正常路径，指出缺边副本曾直接赋值签名，真实缺边可能因绝对基址改变而误判。另一风险是先检查指定队列而漏记实际队列，或把同偏移异堆视作同条件。gs4subject、gs4criteria 分别复核补验设计，要求区分作用域错误和完全缺边、有效改路和记录缺失。

让删除等待后的副本与真实故障走同一判定。记录每个主图 pass 的实际队列和族，按堆等价组、相对区间、寿命、缺边端点和原因比对，保留绝对诊断。两端校准均为 B→C [131072,196608) 缺顺序。整体平移 65536 字节仍属同错，单独将 B 改到异堆或一致地置换两队标记判为条件改变，删除全部提交列表判为证据不足。只更改内存中的记录副本。保留 [早期两组条件变化](evidence/s4c-changed.zip)，不把它们并入最终通过数。原始输出及调整前的判定保留在 out/gs/s4b、s4c、s4d。

## 复现与推广

探针构建使用 CA_SHADER_LIFETIME_PROBES=ON。运行命令如下，重复运行请换用新的结果目录。固定组原例、从清单重放、工具校准和缩减使用同一次进程预算。解压证据包至空目录，给相应的 Python 命令追加 --offline，并将 --results 指向解压目录，即可只读取已存记录。

```powershell
.\build.bat --offline-fetch --with-tracy --no-configure --render-fixtures
python -B Tools/check_gpu_sync.py --results out/gs/s4int1
python -B Tools/check_gpu_queue_dependencies.py --results out/gs/s4int2
python -B Tools/check_gpu_alias_handoffs.py --results out/gs/s4int3
python -B Tools/check_gpu_sync_replays.py --results out/gs/s4e
```

s4fix-build.log 显示 BUILD SUCCESSFUL。三组集成记录分别为 [8 个进程](evidence/s4int1.zip)、[36 个进程](evidence/s4int2.zip)、[46 个进程](evidence/s4int3.zip)。包内含标准流和验证日志，无流水线缓存。原测试与各自的统计开关对照一并保留。GS-03 定向布局的确定性只用于构造输入，并未保证自然分配也有相同的重叠。

单例重放用 --replay 指向案例目录，默认不带故障注入。另给 --repeat-control 可显式复现工具校准。缺旧结果只报告无先前判定。--shrink 接失败目录，输出 reduction.json 和 smallest.json。别名布局在版本 1 中为不可拆分的完整模板。小序列可以删除或简化，预算停止只给出最小已知输入。修订前另用 --explore 33 独立运行了双端两类输入共 4 例及 4 次重放。s4explore 的旧摘要缺少新加的堆等价组与逐 pass 队列，现版离线复核会拒绝这些旧摘要。此项仅作版本历史，不计入最终验收。已用 --replay out/gs/s4d/controls/reduction/smallest.json --api d3d12 重放纯输入，关闭人工差异后通过，见本机 s4short。新增固定回归应留存真实故障原清单、触发条件和已验证的最小 JSON，用同一后端 --replay <清单> --api <后端> 逐字检查，另与原件核对命中条件。工具校准、探索未命中和环境改变都不能作为引擎故障样本。

## 最终证据

[固定集与校准原件](evidence/s4e.zip) 共 755 个文件。[摘要](evidence/s4e.json) 与解压到新目录后的离线复核一致。与 s4int1～3 的三个二进制散列和构建配置均相同。两端各 8 个原例与 8 次重放逐字、依赖、路由、相对放置全部匹配。51 个子进程包括 50 个 GPU 用例和一个提前退出 17 的非 GPU 子进程。提前退出未产生 GPU 报告，保留清单后可重新执行。未观察到自然引擎故障。

两个后端都识别了读回 90、槽 3 第 1 代的下标 1 从 3873813576 改为 3873813577 的副本。输出正确但缺少 B→C 等待的副本也分别被识别。D3D12 重放相同校准重现同错，去掉干预后不再复现。缩减在 32 个候选时停止，21 次非法，11 次重新执行，丢失双读汇合的 5 次和丢失局部写的 3 次均拒绝。接纳删除图 1、图 10 以及槽 5 第一代生命周期，25 步降至 20 步，错误签名不变。

gs4delivery 复核修正后确认两项阻断解除，支持归档。核对四个包与现场原件、缩减清单与独立重放输入一致。初版探索和早期条件变化仅供追溯。

01:52（UTC+8）恢复 CA_SHADER_LIFETIME_PROBES=OFF 后，以相同 build.bat 命令重建。out/gs/s4normal-build.log 显示 BUILD SUCCESSFUL，退出 0。python -B Tools/check_gpu_sync.py --normal --results out/gs/s4normal 两端共 4 个原生进程通过，未生成 sync.trace。[普通构建包](evidence/s4normal.zip) 解压后 --normal --offline 通过。另以当前工具复核前三项各自原始归档的 s1f、s1fn、s2e、s3d，均通过。

## 无人值守整批复审

两位独立复审者检查 226ba35a 至 a6d490e5 及本轮检查器修订。gs_batch_accept 对照原工件、50 项任务和调整依据，核实首推、顺序、归档和时限。12 个归档包共 2319 项与现场逐字节一致，含早期追溯件。gs_batch_regress 检查跨模块影响、错误路径及测试盲点，未发现另建屏障系统或公共接口越界。收尾补验修正了[原生队列归属](../2026-12-22-add-gpu-sync-test-harness/execution.md)及[读者轮转和前缀末写的可见性](../2026-12-22-test-gpu-graph-queue-dependencies/execution.md)。补验只改离线判据，原始采集和结论沿革均保留。

最终用各项对应脚本加 --offline 复核 s1f、s1fn、s2e、s3d、s4int1、s4int2、s4int3、s4e、s4normal，普通组另加 --normal。九组共 238 份原生报告，186 份同步轨迹，均为各次独立运行的原始记录。日志在 out/gs 下各组的 -batch-final.log。两位复审者对照修订版复核通过。普通构建保持探针关闭。未实测单队列设备、设备丢失和持久共页切片。
