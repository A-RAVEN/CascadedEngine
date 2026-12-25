# RA-05 执行记录

基线 af3f4f9b，北京时间 12 月 26 日 01:44 起，目标 05:45。ra05_subject 独立审题、ra05_criteria 审查判据。两人指出原计数表述含糊、单块排序漏掉跨多段情形，补齐原始 ReplaceIfChanged 对照和三模式重试。核实 IOManager_FS 的 TryCombineNext 会把右边旧写放到桥接新写之后，AppendRange 只合并一个后继。WBatch 到 ResourceImportingSystem 的提交与复用见设计 v2。

## 面向测试用例编程专项审查 · 设计

Hardcoding 无字面值或特定位置依赖。Test Overfitting 覆盖方向、段数和模式变化，单块排序会误放多段。Teaching to the Test 通过正式模块写文件、独立模型核对，无私有状态读写。Benchmark Gaming 保留实际批次及工作量，记录额外 seek 成本，不作性能结论。Specification Gaming 不缩小合法覆盖范围，重试、游标和完整同值规则同时适用。Reward Hacking 禁止用重排或仅核前缀掩盖错误，保留旧版、拒绝和全部回归。B03 待复核。

v2 两人复审通过，严格校验通过。无 Seek 续写指上一写结束位置，Update 时不等于 EOF。补查无效输入拒绝对游标、已有队列及模式无副作用。旧版先显式构建真实 SyncIOTests，使用同一模型的首个桥接输入取证，要求观测到原字节错误，退出非零本身不证明缺陷。

### 旧版证据与变更边界

red-build 显式构建 SyncIOTests。旧宿主 red 在 generatedResource 后以实际文件写错退出 1，offset=2 expected=89 actual=66 lengths=137/137。确认 AXB，长度正确仍有静默损坏。新版本额外打印正式 DLL 路径。源仅借用至提交或重试结束，调用方负责保活。不承诺跨批事务或磁盘中途错误原子回滚。

## 面向测试用例编程专项审查 · 实现（验收前）

- Hardcoding。写路径不识别样本名称、序号、位置或负载。仅以正长度源非空及 streamoff 可表示范围为依据拒绝无效范围。连续判断为前段末尾等于下段绝对位置。测试数据与随机种子仅在 OrderedWrites.inc。
- Test Overfitting。单段、多段、反向、嵌套和间隙都顺序处理。原始请求保留至成功，失败与首批替换按同一逻辑重试。全量比对三模式多种输入和最终游标，覆盖超出单个区间的后继反例。
- Teaching to the Test。SyncIOTests 真实模块与公开接口写、独立 ifstream 读和逐字节对照，生成资源及托管保存仍走原序列化器。不读取被测缓存。TestGeneratedAssetCodecs 只调整窗口创建标志，旧断言和窗口拦截不变。
- Benchmark Gaming。相同有效写和重试均计入原提交。单笔直接写，顺序连续请求临时合并，重叠可能多次定位落盘。不声称速度提升或参与跑分。比较、写入、flush 与成功消费仍在同路径互斥内。
- Specification Gaming。ReplaceIfChanged 在原始连续请求上逐字节比较，空洞、重叠和失败探测均走正常写入。读路径使用原缓存，未调用新的任务系统。原资源导入器和既有回归保持原条件。
- Reward Hacking。检查每次 Write、尝试与重复刷新次数、失败路径、内容长度与时间哨兵。三种运行条件均需显式构建宿主、记录同目录 DLL 和实测工作线程数；静态红线复核通过，实际验收另记。

### 验收

sync-build 重编 IOManager_FS，full-build 的 build.bat 成功，随后 final-sync-build 显式重编被默认目标排除的 SyncIOTests。三进程均加载同目录 IOManager_FS.dll。standalone、verify0、verify4 均退出 0，每次 21 组序列 × 三模式 × 直接与失败重试，共 126 组全文件比较。时间哨兵三组，复合并发八轮与原单段并发八轮，生成资源 16384 元素及读写重试通过。实测 WORKERS 0 与 4，各 32 个外层任务完成。manifest 另核对日志和三个二进制散列。

assets 双端 TestGeneratedAssetCodecs 真实宿主运行，含完整写入相同、拒绝写入、后续更新及托管资产写回。两端各 4096 与 1048576 字节两档，每档 8 次重写与 8 次免写，报告、验证日志和关闭通过。证据 evidence.zip 含修复前后命令、失败记录及各进程结果。未用重叠写的时长作性能推断。待交付复审。

### 交付复审

ra05_delivery 核对两份主规范、公开与生成调用、34 项证据和当前六个二进制散列，确认无降标、封装越界或六类红线嫌疑，支持归档。旧版日志未记录 DLL 绝对路径与散列，能依据当时构建、调用和返回核对反例，不能独立重建旧二进制身份。新队列 clear 后保留容量至批析构，覆盖可能增加定位次数。主审核对 B03 从契约待核变为已复现和修复。此前单个区间重叠通过的记录不能证明跨段顺序，改以本轮覆盖与重试为依据。
