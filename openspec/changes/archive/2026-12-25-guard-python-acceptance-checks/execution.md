# RA-01 执行记录

基线 5e75ef0e，目标 2026-12-26 00:50 UTC+8。用户队列按 RA-01 至 07 顺序，后续截止时间依次为 03:15、04:15、04:55、05:45、07:30、08:45，整批复审目标 09:30。

## 前审与修订

- ra01_subject 先按使用者视角指出误判来源，包括 -O 不继承、-OO 缺文档串、缺依赖、旧报告、预期失败混用和非默认参数。复查补充窗口与同步三条内联脚本和封装问题。
- ra01_criteria 查到发布测试改写 build 模块和私有检查器，子阶段 PASS 可能早于失败。核实 build.bat 与 build.py 本来已传递非零退出，保留。模型的 --product-dir 不覆盖 --fixture，两者分别检查。
- 已采纳至设计 v2、增量规范和任务 2.3、2.4、3.3。两名审查者均复核同意按 v2 实施。外部校验只用于隔离目录，正式入口固定原有核验。原件在基线提交保留，未改历史成绩。六类开工前专项见设计。

## 验收前实现专项审计

两名审查者复核实际矩阵。采纳 ra01_criteria 的意见，组件损坏仅选恰有一个 setter 标记的文件作单次字节替换，双流检查假成功。双方同意冻结。原命令、实际输入和独立子进程比较分开记录。

| 基线文件 | 原断言行号 | 断言内调用 |
| --- | --- | --- |
| Tools/CodeGen/check_binding_fingerprint.py | 40, 41, 43, 46, 51, 52, 92, 95 | cpp.read_bytes, cs.read_bytes, f'0x{expected:016X}'.encode, fingerprint, interface_fingerprints, len, str |
| Tools/CodeGen/check_binding_model.py | 91, 93, 94, 95, 96, 97 | (directory / 'sample__Flags.Bindings.cs').read_text, re.search |
| Tools/CodeGen/check_binding_publication.py | 43, 45, 47, 48, 52, 56, 57, 60, 61, 74, 77, 78, 80, 81, 82, 84, 85 | (directory / 'publish__First.Bindings.cs').read_text, build.build_bindings, contents, log.getvalue, str |
| Tools/CodeGen/check_binding_slots.py | 39, 41, 53, 54, 56, 57, 60, 64, 66, 73, 74, 79, 80, 81, 82, 89, 92, 98, 140, 141 | any, check_alignment, collect, cpp.read_text, cs.read_text, emit, emit(['double', 'float', 'int']).rstrip, emit(['double', 'float', 'int']).rstrip().endswith, len, lock.read_bytes, native.index, str |
| Tools/CodeGen/check_graph_records.py | 64, 68, 72, 73, 79 | (directory / native.name).read_bytes, (directory / path.name).read_bytes, cs.read_text, native.read_bytes, path.read_bytes, str |
| Tools/check_asset_codecs.py | 225, 226, 227, 228, 229, 230, 231, 232, 233, 236, 290, 292, 296 | all, doc.replace, host.split, host.split('s_knownCommands =')[1].split, len, re.findall, re.search, set, web.split, web.split('event: ')[1].split, web.split('interface AssetEntry {')[1].split, web.split('type CommandName =')[1].split, web.split('type ErrorCode =')[1].split |
| Tools/check_game_modules.py | 151, 155, 158, 160, 163, 258, 260, 268 | (output / f'component-{shot}.png').stat, (project / 'CAAssets/Custom.scene').read_bytes, (project / 'CAAssets/Editing.scene').read_bytes, (project / 'CAResources/Editing.scene').read_bytes, custom.read_bytes, len, source.read_bytes |
| Tools/check_scene_components.py | 92, 95, 97 | len |
| Tools/test_gpu_memory.py | 110 | gpu.read |
| Tools/test_tracy_cli.py | 19, 21 |  |
| Tools/check_gpu_regression.py 内联 | 53, 91, 92 | 窗口句柄、标准输入握手和同步落盘 |

- 硬编码。逐项核对 146 个现役脚本的 AST 与内联代码文本，无剩余原生断言。保留原协议、字段、槽顺序和阈值比较，未按运行模式或样本放宽。
- 测试过拟合。清单覆盖常规构建、模型夹具、反向槽、GPU 内存、Tracy 和子进程。42 个归档 Python 原件不充当现役验收。
- 应试式开发。直接执行生成、落盘、校验与发布。原缓存命中检查补核真实校验目标。构建模块统一发射及发布，独立包走单独目录，移除对 _check_bindings 和全局的替换。
- 跑分作弊。无性能判定。保留原构建、编辑器和离线处理工作量。
- 规格投机。逐项核对原表达式，对比中发现两处指纹布尔比较可能变为链式比较，验前已恢复括号。保留真实引擎完整判据及故障注入。
- 奖励黑客。中间输出只报检查进度。真实父链为 build.bat → build.py → 正式检查器，非零失败保留。优化矩阵以子进程实际等级、终态和特定诊断判断，拒绝无关非零。

本次静态审计允许进入验收。是否恢复 A13 结论取决于实际验收及独立交付复审。

### v3 实现复审

第一轮 matrix.log 在普通模式观察到错误被另一条构造路径的正确文本遮蔽。两名原审均同意 v3，逐调用校验完整实参，强句柄和借用路径均须存在。负例从原字节分别单次交换，按各自诊断区分。按六项复核，限制只用于现有槽夹具，保留原动态生成和真实回调表，未减少执行或更换判据。


## 实际验收

- Windows 本机 Python 3.10，build.bat --offline-fetch --with-tracy --no-configure --render-fixtures，RelWithDebInfo，退出 0，BUILD SUCCESSFUL。保留原 MSBuild 警告。构建和下列命令日志、进程退出及运行环境见 evidence.zip。首次 CodeGen 调用误传 undefined，首次组件和资产取到旧 Debug 绑定缺 SnapshotSession，均不计检出。修正到当前 out/build/x64-relWithDebugInfo 及 CascadedBindingDir，再执行。
- components2 和 codecs2 通过。matrix3 使用同次组件输出和真实 CodeGen。共 65 个子进程，五种模式各 5 正 8 负，包含强句柄与借用两处单点错序。按子进程实测优化级别与诊断验收。负例只证明对应检查。首轮 matrix.log 保留首个漏检。
- slots3、model2、publish2、fingerprint2、graph2、gpu、tracy、watch 与对应优化环境均通过。模型含 fixture 和 self-test。监控 5 项及 Tracy 16 项。GPU 内存只复用 c-v3-all 作为读取与错误输入回归的检查器输入，两端各拒绝 42 项，未重评历史性能。
- Vulkan TestEditorAgentControl 的 --component-inspector 和 --ecs 使用独立新建工程，原报告均为 pass、内外退出 0，分别覆盖场景与组件、ECS 路径。原始目录在 tmp/game-modules-editor-vulkan-p2tg444u 与 tmp/game-modules-editor-vulkan-ijueoct6，核心日志与判定文件一并打包。迄今未发现历史运行启用优化的证据。


### v4 实现复审

ra01_delivery 首轮拒绝归档。核实真实父监督器先报 log-limit 会掩盖握手失败，发布目录参数和错误归因也需加强。两名原审复核 v4 通过。已落实原同步日志和 27 B 后续数据逐字比较，用同一监督器错误握手检验。发布前检查目录、分片和产物名，保留原正式入口，核对坏头语法定位。六类复查无尺寸名单或模式例外，故障仅为隔离输入，未改工作量，真实父层不能靠长度或无关诊断通过。


## 交付结论

ra01_delivery 复核修订后确认父层握手、隔离发布范围和错误归因三项已修复。watch4、watch4env 各 5 项通过，publish4、publish4env 均捕捉预期语法错误并通过，matrix4 的五模式 65 个进程符合判据。build-env2 为初版缓存重核，最终 build-v4 按相同参数普通构建退出 0，BUILD SUCCESSFUL。证据包已补齐并逐字核对运行目录与 CRC。A13 关闭。此结论覆盖现役工具，未将归档原始证据用作新的交付成绩。
