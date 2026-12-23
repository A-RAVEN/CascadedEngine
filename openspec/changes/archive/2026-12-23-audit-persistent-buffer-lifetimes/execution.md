# GM-02A · 持久 Buffer 生命周期审计

2026-12-23 11:17（UTC+8）从 21e0a7e0 开始，含复审与归档的目标时间为 14:30。当前 PC、本地离屏，不登录。保留并行 3D 改动。

## 实验前审

gm2subject 根据实际输入核出单目标千写、千目标、真实渲染参数的区别，指出额外 DataSrc、遗留强引用与读回等待都会污染归因。gm2criteria 核对 Vulkan 创建路径，指出缺少传输源用途的目标不能直接复制，连续组半释放也不能视为物理内存减半。采纳专用 Shader 验证、三种分进程采集及独立对象/逻辑条目两套计数。两位审查者均指出共享材质的一次改写可更新千条参数，参数块创建不等同于 GPUBuffer 创建。设计新增固定场景、数字参考、样本范围和提交计时边界。D3D12MA 的系统头不在 Ninja 普通依赖清单中，改以真实编译规则及同环境预处理取证。

两位独立审查者复核后支持执行。采纳最后两处文字修正，明确测试所需计时保持开启、全改后仅偶数放手。验证输出预填哨兵，避免漏写被上次输出掩盖。openspec validate audit-persistent-buffer-lifetimes --strict --no-interactive 通过。

## 实施与实测

改动限于测试宿主、夹具、离线分析和文档。测试只调用公开的 Buffer、图提交、完成点、读回与现有 GM-01 快照。对 Mesh3D 的插桩只写入本轮测试的项目副本。生产分配、共享策略、同步和接口均不变。

本次 RelWithDebInfo、CA_SHADER_LIFETIME_PROBES=OFF。D3D12MA 600949266be004553f74c9ef809384380a9d44cf 的编译单元实际包含 Windows SDK 10.0.26100.0 的 d3d12.h，宏值 616，未编入需要 618 的自动探测。现有主分配器未禁止偏好小 Buffer committed。专用分配按分配器的堆归属记账。VMA v3.1.0，009ecd192c1289c7529bff248a16cfe896254816。按已验证的用途 34、步长与后端实现核对，Vulkan 的单次请求是 80 或 80,000 B，eStorageBuffer | eTransferDst，eExclusive，VMA_MEMORY_USAGE_AUTO，flags 为 0，交给 vmaCreateBuffer。参数来源为描述符与调用路径，未截获驱动调用。仅报告当前构建与本机，未测试 Tight Alignment，也不推断驱动能力。编译规则、预处理命令、头文件记录及指纹在 commands.zip。

| 采集 | 入口与成功判定 | 结果 |
| --- | --- | --- |
| GM-01 | 原统计、外部纹理、六档上传和传输、退休开关对照 | 两端共 28 个进程。D3D12 千写两页、零临时分配。别名场景各有四张输出逐像素通过。Vulkan 15 次原生绑定、10 项无引用、2 次复用、2 个分配共 49,280 B。D3D12 5 次绑定、0 项无引用、1 个分配共 327,680 B |
| 持久目标 | 两端 × 两种组织 × 详细、计时、验证 | 12 个进程。每个三轮、7,803 次写入。详细组各 47 份快照。独立组每轮新建 1,500 个，连续组 1 个。原生逐字比较加独立参考校验有效数据共 1,560,000 个 32 位字。每轮另核对 500 条失活位置哨兵 |
| Mesh3D | TestViewportGraphs 千对象，wait 和 skip 成对检查 | 两端各两进程，共 420 帧。逐帧核对计数、提交和退出，四组第 37 帧非背景图像哈希均为 7346525848951370867。未做全帧图像对照 |
| 否定样本 | 内存或临时目录副本，原件只读 | 每端 GM-01 原有 42 项及新增 24 项均被拒绝。包含错代、缺阶段、提交点、物理写入、静态周期变化、步长、结果内容、跨后端替换日志和退出矛盾 |

[网页审计](../../../../docs/gpu-buffer-memory-audit.html#lifetime) 列出分配域、空闲段、用途排序、CPU 分段和 80 B 入池建议。D3D12 独立组冷建 65,536,000 B，首轮放手且等待完成点后仍留存 1,500 个，次轮新建时达到 163,840,000 B。连续组冷建 131,072 B。Vulkan 两组冷建均为 80,000 B。三轮后显式排空，各组目标归零。留存按账上存活数减调用方持有数计算，无法据此把引用逐一归给某个持有者。上传源和图内别名不计入持久目标。不以块容量推断泄漏、碎片或驻留。连续组仍然逐条写入，不能据此承诺共页收益。

## 复现与证据

以下为本轮命令，最终均为退出 0。重新采集请用空的新目录，Mesh3D 的 run 目录名由工具生成。

```powershell
.\build.bat --offline-fetch --with-tracy --no-configure --render-fixtures
python -B Tools/check_gpu_memory.py collect --results out/gm2/life1 --suite persistent --backend both
python -B Tools/check_mesh_pressure.py --results out/gm2/mesh1 --objects 1000 --fine --buffer-audit
python -B Tools/check_gpu_memory.py collect --results out/gm2/original1 --suite all --backend both
python -B Tools/check_gpu_memory.py summary out/gm2/original1
python -B Tools/check_gpu_memory.py summary out/gm2/life1 --suite persistent
python -B Tools/test_gpu_memory.py out/gm2/original1 out/gm2/life1
python -B Tools/mesh_buffer_audit.py out/gm2/mesh1/run-mhop12fa
```

构建耗时 134.1 秒，BUILD SUCCESSFUL。首轮离线 Mesh3D 复算输出重定向时 cp1252 无法编码中文，退出 1。改用可跨控制台编码的 JSON 转义，原命令复跑退出 0，结果与原采集 JSON 完整相同。保留 mesh-check.log 与 mesh-recheck.log。未因输出问题重复采集或丢弃帧。

evidence/manifest.json 记录压缩包指纹、文件数及本轮脚本 DLL 指纹。将 original1.zip、life1.zip、mesh1.zip 各解压到独立同名目录后可直接复跑最后四条，只需替换输入根，mesh1.zip 直接包含 run 目录内容。保留子进程命令、配置、原始报告、日志、快照与逐帧 CSV，不打包临时项目、缓存或可执行文件。life1/build.json 的六项指纹在采集前后及其他两组采集后复核一致。五个包共 473 份文件，已逐份核对原件、校验压缩包并解压到空目录复算。

## 收尾复审与修订

gm2_accept_final 按 21e0a7e0 原始要求复核执行与验收，确认 28 个 GM-01、12 个持久目标及 4 个 Mesh3D 进程的原始证据和审计表相符。补录 VMA 请求来源，保留全部旧检查。gm2_regression_final 审查了实现、跨模块依赖和回归，未发现生产状态越权。两人均指出同布局不同后端的验证值相同，整份替换验证日志可能未被发现。逐个核对首轮 12 份宿主实例、后端及完成点记录，四个验证进程的编译目标对应 DXIL 或 SPIR-V，未发现错配。

修正后 collect 自动写入 captures.json，记录构建、运行 ID 及该组配置、进程日志、测试日志、报告和可用快照的指纹，summary 检查对应关系。没有将实例地址当作长期接口约定。life1 保留原始数据，其索引由复审时对照初版压缩包逐文件核对后补建。life2 以完全相同的设计重新采集，自动产生索引。52 个受控进程的运行 ID 均唯一，两轮构建指纹和四组详细阶段汇总逐项一致。网页时间一律取首次数据。两轮分别验证 132 项否定样本，含交换验证日志的四例。Mesh3D 离线检查增加原汇总一致性。diff 新增持久目标入口，单列各分配器和域的增量，旧入口不变。以下修订回归命令均退出 0。

```powershell
python -B Tools/check_gpu_memory.py collect --results out/gm2/life2 --suite persistent --backend both
python -B Tools/check_gpu_memory.py summary out/gm2/life2 --suite persistent
python -B Tools/test_gpu_memory.py out/gm2/original1 out/gm2/life2
python -B Tools/check_gpu_memory.py diff out/gm2/original1/vulkan-TestGPUMemoryStatistics-on small.baseline small.held
python -B Tools/check_gpu_memory.py diff out/gm2/life1/vulkan-separate-detail persistent.baseline persistent.r0.refill.completed
python -B Tools/check_gpu_memory.py diff out/gm2/life1/d3d12-separate-detail persistent.baseline persistent.r1.held
```

两名复审者对修订后全部证据独立复核，确认原件与五包一致，新增否定样本、分配域增量及 Mesh3D 重算有效，均支持归档。按意见补充说明否定样本的副本位置和离线复算的汇总输入。OpenSpec 任务 10/10，单项严格校验通过。

归档同步两条要求。检查归档与 RoadMap 双向路径、网页结构和本地锚点通过。首次全量严格校验提示主规范替换占位符后的用途说明不足 50 字符，补充持久目标、上传与别名的统计边界后重跑 openspec validate --all --strict --no-interactive，178 项通过，零失败。
