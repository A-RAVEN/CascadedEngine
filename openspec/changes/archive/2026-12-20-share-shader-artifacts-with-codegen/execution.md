
# S16 执行记录

基线 379f519，北京时间 18:15 截止。A/B 指出纯库与附加投影契约歧义、精确模块数、只读构建触发条件与手改保护问题。核实 build.py 的 --render-fixtures 分支、两个独立模块、.hslang 依赖及 S15 主规，修订 proposal、关联规格、设计和构建任务。证据在 out/s16。

r1 双方复核通过。区分旧命令和联合构建，反射专用结果仅核对投影及真实取码，不假设保存运行时程序。

前审加审 r1.1 双方通过。实际入口 python -B Tools/build_project_shaders.py Samples/Mesh3D --backend vulkan --backend d3d12 --manifest ShaderParameters.json --manifest ShaderParametersV2.json --candidate out/s16/mesh-r2。首次日志带终端复位符导致收据解析失败，见 logs/mesh-r1.log，修复后见 mesh-r2.log 及 mesh-r2/.build 两个目标的 JSON。build.py 中 --render-fixtures 以 --check-generated 在外置目录构建两库，仅检查受版本管理的生成文件。原生 CLI --project 每目标一次，清单按模块集合去重，记录请求、输入、投影、装配与程序摘要。库装配仍在后端内，独立生成保留原入口。

logs/joint-r1.log 同样观察到测试 ANSI 前缀，剥除后仍严格比对 trace。logs/joint-r2.log、joint-r2/ 记录双清单双库 4、单库 3、无清单 2、只投影 2，解码库、投影和两个生成类引用一致。初次联合回归通过后补入 r1.1 对已安装项的保护及反例。logs/index-r1.log 为 exercise_index 独立运行，错误请求、输入摘要、模块、目标、宏、装配摘要、文件缺失、内容漂移、投影身份及外层摘要均按对应原因拒绝。语义反例同步重算外层摘要。跨清单逻辑冲突拒绝，合法物理矩阵差异通过。

build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 成功，见 logs/build-r1.log，打印 Mesh3D 四项和 RenderGallery 六项真实目标编译（Triangle 仅入库）。Tools/check_shader_writers.py --bin out/build/x64-relWithDebugInfo/bin --results out/s16/writers-r1 读回通过，见 logs/writers-r1.log 和独立捕获。该独立反射回归仅用于验证写入，联合共享以项目测试为准。

复审定位到 r1.1 新增反例在测试内引用了已移除的 snapshot，原始失败见 logs/project_shader_parameters-r3.log。改为直接记录字节与时间戳。另核实最初按目录前缀和后缀过滤的输入快照与实际 Slang 枚举不一致。经双方前审通过 r1.2 后，仅排除本轮已受保护的确切输出和暂存文件。python -B 调用 Tools/check_joint_shaders.py 的 exercise_membership，见 membership-r1/ 与 logs/membership-r1.log，确认两新增文件双端各自真实编译及 .g.h 直接被包含；三次写入均在两端完成后，原编辑保留且其他文件不变。r4 进程先于 r1.2，最终验收另跑 r5。

最终 --render-fixtures 构建及候选以相同参数复验，见 logs/build-r5.log、mesh-r5.log 和 mesh-r5/。out/s6/command.cmd python -X utf8 -B Tools/check_project_shader_parameters.py --bin out/build/x64-relWithDebugInfo/bin 全部成功，r4 验证 r1.1，r5 在最终快照修订后覆盖 r1.2 及全部前项。logs/project_shader_parameters-r5.log 包含实际安装五件后第六件失败的旧件恢复和新建项撤销、已装及待装项人工编辑保护、重试、只读及候选、联合生成 C# 和 C++ 真实编译、无原生文件的默认路径和独立生成兼容。

独立交付复核复算六项产物及 76 份写入器捕获，两个阻断问题均已用 r5 证据复核关闭，支持归档。

## 整批复审补充

最后一次检查与覆盖之间仍可能收到原子保存。追加 Tools/check_joint_shaders.py 安装临界区用例，s18a、s18b 独立前审通过。保留末件失败、安装前后更改和重试，改在实际安装函数边界拦截。确认首件已真实换代、第二件分别已有和缺失，在最后检查之后原子保存一份不同内容，再调用真正的安装函数。要求拒绝原因明确指向第二件 output changed。比较完整树与基线，仅用户保存的字节与时间允许变化，预期值必须在保存当时记录。

Windows 使用 ReplaceFileW 获取实际被替换文件，最初缺失的目标用不覆盖现有文件的 rename。首轮 out/s16/logs/project_shader_parameters-batch1.log 失败在独立 v2 生成的第二次写入故障未触发。核实 Tools/check_typed_project.py 仍在拦截 os.replace。与联合构建一样，在实际安装函数拦截，继续在第一件已真实改变后强制第二件失败，保留原有完整断言和旧件、缺件两种情况。

MSVC 环境执行 python -B Tools/check_project_shader_parameters.py --bin out/build/x64-relWithDebugInfo/bin，out/s16/logs/project_shader_parameters-batch2.log 全部通过。含独立 v2 第二件失败恢复、两次联合发布更换五件后失败回滚、SceneColorV2.g.cs 在真实安装前最后一刻被保存的两种初态、既有安装中及安装后用户修改、双语言公开 SDK 消费。测试平台为 Windows，未运行其他系统分支。

整批复核发现回滚在检查与删除或覆盖之间还有空隙。改为先移走对象，再检查实际移走的文件，仅以无覆盖操作放回。s18a、s18b 补充前审通过。Python 独立目标，原有和缺失 × 回滚前和实际移空后原子保存。C# 真实 ProjectPublication 发布，原有和缺失两种 commit 内原子保存。区分初始、候选、用户三种内容，确认已安装，匹配指定异常实例、用户保存时的字节和修改时间、完整目录。移空注入只在 Python 运行，C# 无覆盖移动和 IO 错误保留副本为代码核对。

out/s16/logs/project_shader_parameters-batch3.log 原完整命令通过。四种回滚时点和初态组合均捕获预期的异常对象、最新保存和时间。最后安装前的两种竞争及原失败注入仍通过。

整批两名独立复审者复核正向发布及回滚修订，核对真实替换、回滚时点及既有断言，原问题均已解除。
