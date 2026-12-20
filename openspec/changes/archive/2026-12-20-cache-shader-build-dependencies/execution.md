
# S17 执行记录

基线 20d053f，北京时间 20:00 截止。前审 A、B 指出 import 辅助模块不可作为无入口库模块，需真实带效果的选项、模板和传递头，命中不能套旧 trace，S16 工程快照不覆盖外根。挂载回归里的像素来自重新编译的库，不能证明删除缓存后能读回。本地 Slang SDK、既有探针、两种 DXC 环境和双端读回入口已核对。按 r1 修订，证据在 out/s17。

r1 A/B 复核通过。新增文件访问和依赖交叉校验、真实工具链身份、带锁自包含记录、--cache/--no-cache、有序 --include 与目标专用 --define。基础文件接口首轮在 logs/mesh-cold.log 与 mesh-hot.log 报告 Unobserved Slang dependency，SDK 将文件名改成 name:hash，SPIR-V 内嵌路径也变了。改用 ISlangFileSystemExt 提供与默认一致的本机绝对路径，logs/mesh-ext1-cold.log、mesh-ext1-hot.log 四项冷编译和四项真命中，旧锚 logs/baseline-r1.log 通过。运行命令为 python -B Tools/build_project_shaders.py Samples/Mesh3D --backend vulkan --backend d3d12 --manifest ShaderParameters.json --manifest ShaderParametersV2.json --candidate out/s17/mesh-<轮次> --cache out/s17/cache。

首次综合缓存测试 logs/cache-r1.log 在 reorder 判据失败。核查 test-r1/{shadow-again,reorder} 的真实库，SPIR-V 均包含 4 处有序 -I 文本。交换搜索根会改变所有 SPIR-V 程序中的调试信息，DXIL Typed 程序摘要不变。两位审查者独立核查后批准 r1.1，增加四处内嵌参数顺序检查并更正目标摘要变化集合，保留全部重编和干净构建对照。

r2 使用常规 PowerShell 运行 python -B Tools/check_shader_cache.py --bin out/build/x64-relWithDebugInfo/bin --results out/s17/test-r2。logs/cache-r2.log 和 test-r2 中冷编译四项，热构建及模板改动均为零，独立进程逐项对照禁用缓存的结果。覆盖入口、共享、import、同时间戳传递头、改名/遮蔽/删除及恢复、搜索顺序、截断与错目标修复、DXIL 宏与条件依赖、双进程并发和随后热构建。logs/ninja-ext-r2.log、ninja-host-r2.log 连续构建宿主，后者六项均命中。

python -B Tools/check_shader_cache_integration.py --bin out/build/x64-relWithDebugInfo/bin --results out/s17/integration-r2 --alternate-dxc "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64/dxcompiler.dll" 见 logs/integration-r2.log 和 integration-r2。实际载入的 DXC 改变后只重编 DXIL，双库与干净结果一致。编译中更改输入、语法错误和安装前改动外根均被拒绝。移除缓存后 PID 28236 挂载已有两库，步长 160/140，实机读回八像素。logs/results-s17r2.json、compare-s17r2.log 和 probe-*-r2.log 记录双 API 导入、挂载、既有 15 模块兼容、双目标回滚和保留产物探针。

build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 成功，logs/build-r2.log。MSVC 环境 python -B Tools/check_project_shader_parameters.py --bin out/build/x64-relWithDebugInfo/bin 全部通过，见 logs/project_shader_parameters-r2.log，含旧 S16 的冷态计数、回滚与双语言 SDK 消费。

交付复审查到多目标最后装配期间的输入改动可绕过分目标检查，命中报告缺少自身目标。核实 S15 允许源根移走后离线装配，按 r1.2 限定实时复核条件。前审 A/B 均通过，要求明确识别首目标与文件，双根独立且四件确有差异。第二装配回调只直接覆盖安装前复核，安装后校验走原有回滚分支，不宣称注入安装后修改。

r3 统一在共享 Compile 整组返回前、Publish 安装前和安装后校验活动输入，CLI 不再各自验证。公开事件内带目标。共享入口也用实际源根拒绝其内部的缓存目录。ShaderBuildProbe.exe Test/ShaderParameters/Typed out/s17/probe-<模式>-r3 <模式> 在 vulkan、d3d12 和 both 下均成功。logs/probe-both-r3.log 两次明确拒绝 spirv Shaders/a/Z.slang 和 left 下完整路径。两个命中回调均核对目标和零链接，两套实际装配器在位，四个不同候选未替换旧版，恢复后重试匹配。原有两次锁第四件回滚均安装三件后触发。logs/integration-r3.log 与 integration-r3 再次验证工具链、过期输入和缓存删除后实际双端读回。

复审者复核三项修订通过，源树内缓存拒绝属代码核查。最终 logs/cache-r3.log 和 test-r3 全部通过，logs/build-r3.log 为 BUILD SUCCESSFUL。双进程证据确认重叠及结果一致，不推断具体锁交错。

## 整批复审补充

原生全目录请求启动时枚举模块，整组复核时只检查已编译依赖，可能漏掉后来新增的独立模块。追加的 CheckLiveInputs 由 s18a、s18b 独立前审通过。针对左根全选且启用缓存，第二个目标回调新增实际模块，要求首目标点名左根成员变化。显式选择时在相同位置新增也只产原模块。第二端实际装配后新增，只改左根，要求旧四件均不变，四候选各自不同，去掉新增项后原请求重试匹配。保留既有三模式、源修改、回滚和离线装配。

运行 MSVC 环境 cmake --build out/build/x64-relWithDebugInfo --parallel 12 --target ShaderBuildProbe D3D12RenderBackend VulkanRenderBackend ShaderLibraryCompiler，重跑原三模式命令输出至 out/s17/probe-<模式>-batch1。out/s17/logs/probe-both-batch1.log 两次 module set changed 均为 spirv 和 left，显式选择对照、双端原有依赖拒绝、两次回滚和重试均通过。build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 成功，见 out/s17/logs/build-batch1.log。原缓存集成命令改输出目录 out/s17/integration-batch1，见 out/s17/logs/integration-batch1.log，外部头变更拒绝、删除缓存后两端加载和读回通过。

整批两名独立复审者复核全选与显式选择对照、离线行为、早晚拒绝和回滚证据，确认原问题解除。
