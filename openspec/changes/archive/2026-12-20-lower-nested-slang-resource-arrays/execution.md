# S12 实施和验收记录

基线 8b059f3。北京时间 12 月 20 日 01:39 开始，目标 04:00 前完成 9 项。当前 PC 可复用 Slang 2026.24.2、Vulkan SDK 1.4.350.0 的 SPIRV-Tools 库、spirv-val、spirv-as、spirv-dis 和 dxc，使用与 S11 相同的构建配置，不需要登录或外部设备。

## r1 方案及验收判据

- 保留 S6 原始文件、反射及当时日志。对 out/s6/raw 的 multi、mixed、flat、resources 逐一复制并重跑 spirv-val --target-env vulkan1.3、spirv-dis、dxc -dumpbin，保存 SHA-256。前两份 SPIR-V 必须是 04655，后两份应合法。原始探针的调试路径可能不同，不能凭原始文件摘要断言正式编译器字节一致。
- 正式反射与普通编译共用 ShaderCompilerSlang 下的独立 SPIR-V 组件，提供受限的字节转换和验证契约，Vulkan 导入在库接收处按模块和入口复验。固定维度相乘，常量下标折叠，分步保留公共前缀，动态使用同宽乘加、不增设备能力。有歧义的指针逃逸给出诊断。普通数组与 DXIL 维持原样。禁止以文本替换或重新绑定掩盖错误。
- 每个原样例独立作为一份库发布，保留 S6 原有 Root 名称。测试宿主经公开 IShaderCompilerManager 转发真实编译，逐入口取进入导入器的最终字节。核对清单摘要、解码的库内布局与 --reflect 对应模块一致，由完整字节及前置长度精确定位库中程序，逐一提取、计算摘要、运行同一外部工具。检查 set/binding、变量类型、长度、访问链、采样配对、前后资源、混合常量偏移和 DXIL 寄存器，不仅检查反汇编出现某个整数。S10 的 check_project_shader_parameters 和 check_shader_layouts 复验真实生成，两语言编译仍覆盖多层索引。
- 离线附加用 spirv-as 生成明确标识资源和访问的夹具，分别用完整 OpAccessChain 与分步链覆盖 12 个常量组合，按独立行优先坐标和最终逐项访问确认 0..11。使用在现有目标能力内的动态均匀索引，跟踪最终指令数据流，用全部坐标代入验证外层乘 4 加内层，检查未添加能力。已带 NonUniform 的输入保留其原标记语义。所有正例通过 Vulkan 1.3 验证。
- S8 真实 GPU 测试保留原覆盖，另外用同样全屏三角形、1.375 处最近点寻址。两份可绘制伴随模块更名以隔离同库声明，纹理各含四个像素，红通道区分 12 项与首尾，绿通道区分 repeat、mirror、clamp。multi 分别读首、全部 12 项、尾，mixed 分别读 12 项及不同常量。交换 9 与 3 的纹理、交换 2 与 0 的采样器，逐像素逐通道精确对照，验证其余项不变。保留两端原始日志。
- 回滚验证使用独立宿主，封装实际编译管理器。先成功发布同一个含顶点与片元的模块、生成两个语言输出。二次调用正式 CompileShaderLibrary，保留首入口，第二入口在编译后传入已证实 04655 的 fragment，验证日志定位模块、入口、具体 VUID，失败不得改动原库、清单及已生成文件。生成另由其本身入口的失败回滚用例覆盖，不把导入失败视为已执行生成。生产代码不注入故障分支。常规构建与现有双端集成回归，严格校验 OpenSpec。

## 前审修订 r1.1

A 指出对称求和、同色和位置互换会掩盖错误，分步源码还可能被优化。B 要求分别走原件发布和生成入口、验证非四的内维、分流前验字节、独立触发发布失败。落实如下。

1. 原件保留同名冲突反例，去掉布局脚本的反射后跳过。multi 和 mixed 各自独立清单，生成并编译 C# 和 C++ 两层索引的真实赋值。运行时在新增可绘模块经 S8 公开参数对象设置并读回真实数据。原始单片元模块没有顶点，验收到发布、字节和编译为止。另保留原 S10 同名冲突和去歧义后的合并编译。对普通工程运行 shader_target_layouts 复查原 v2 表前缀。
2. 测试宿主在实际编译的 GetResults 处转发，记录所有真实导入字节。原始探针使用相同 SDK 的 S6 原始字节复验和留档，生产模块自身在反射与普通编译分流前完成变换验证。拒绝用非法第二入口只检查旁路结果。失败时还单独在项目生成与 --check 的编译进程边界重复注入同一验证失败，保留代码和时间戳，正例须先独立生成通过。
3. 离线使用 [3][4] 及 [2][3][2] 两种形状，覆盖完整、分步、动态和带共享前缀的链。对所有坐标按各自维度行优先期望计算，比较能力、下标语义、普通数据与邻槽。高级指针越界和额外的设备特性不在本次支持范围，不以新能力作为放行前提。

4. 图像共 14 个身份，对应 12 项和相邻首尾。采用各自独立模块库，核对程序表内完整程序的长度及字节、入口名称与程序摘要的引用关系，不能只找 SPIR-V 魔数或解码 CALT0001。

r1.1 已经前审双方复核放行。四纹素在给定 UV 下的 repeat、mirror、clamp 期望分别为 1、2、3。

## 原始输入与变换实现

out/s12/raw 是从 out/s6/raw 逐字节复制的四份双端原始程序，*.json 为本轮修改编译器二进制前重新运行 --reflect 的输入，*.val、*.asm 为本轮重新生成的验证和反汇编结果。logs/raw.log 记录八份 SHA-256。multi、mixed 的 SPIR-V 均明确报 VUID-StandaloneSpirv-UniformConstant-04655，flat、resources 合法。multi 的 DXIL 从 t1 开始，在 t10、t4 取样；mixed 是 t9/s2、t3/s0。S8 的运行时已经在按行优先展开逻辑资源，无需改后端索引或驱动特性。

## 第一轮集成

ShaderCompilerSlang 下的 ShaderSpirv 静态组件使用本机 Vulkan SDK 的 SPIRV-Tools。它保留资源变量 ID 与所有 set、binding，为多层句柄数组建立独立指针类型，按访问链组合下标，消除中间指针。离线测试宿主通过公开编译器和后端导入函数转发，不读其他模块私有实现。编译器分流前和 Vulkan 库接收处均验证最终程序。最初 SPIRV-Tools 的 Parse 空头回调引发 bad function call，修为显式回调后 ninja-r2 编译通过。

- Tools/check_nested_resources.py --bin out/build/x64-relWithDebugInfo/bin --results out/s12/nested-r1 --invalid out/s12/raw/multi.spirv 由 MSVC 环境启动。各单模块目录下保存了 .shLib、清单、捕获程序、按文件路径与入口摘要从程序表读回的真实字节、外部验证与反汇编。multi、mixed 均通过，DXIL 与原来寄存器相符，两份原件各自在独立项目真实编译两种语言的索引赋值。rollback 正例有 vert、frag，失败日志定位 Shaders/rollback.slang 的 frag、04655。生成器负例在测试脚本代理编译进程处调用同一校验器，并分别触发普通生成和只读检查；检查前后库、清单、两份代码内容和时间戳。
- Tools/check_spirv_chains.py 的 chains-r1 目录共 12 组，各自留原始与处理后的汇编、字节、工具命令和 coordinates.json。另在 raw-chains 初验每个原始模块都确实触发 04655。常量、动态均匀、已标记的非均匀链共 240 次坐标对照加邻槽检查，不以离线结果推断硬件额外支持。
- logs/results-r1.json 的 TestNestedShaderBindings 与 TestShaderImageDependency 在 Vulkan、D3D12 均通过。原有绘制保持，新增 5 次绘制共每端 88 个 RGBA 像素，分别识别 9 与 3 和采样器 2 与 0。普通项目与 Mesh3D 的 shader_target_layouts 复验 v2 表前缀不变。

### r1.2 发布契约复核

独立复审发现合法的另一份片元程序也可能与候选反射不匹配。保留原 04655 负例，另把 rollback 第二入口换成已独立通过 Vulkan 1.3 的 mixed frag，首入口不变。两者均为 frag，mixed 是常量块、12 张纹理和 3 个采样器，rollback 是首图、12 张纹理、尾图和单个采样器。验证拒绝原因必须为模块、入口和资源契约不匹配，原库、清单与生成文件保留。只核对入口实际存在的资源，允许编译优化移除不用的声明。另修正动态无符号窄下标的扩展按源类型取值，再同宽转换。

另以同一库合法 vert 原字节替换第二个 frag，必须定位声明与实际入口名或阶段不符，不以合法验证替代入口对应关系。

r1.2 两位复核通过。vert 替换 frag 同时改变名称与阶段，只证明组合拒绝。

## r1.2 修复及证据

在 ShaderCompilerSlang/Spirv 的公开组件内对照 DescribeShaderBindings，按实际存在的 set、binding、资源种类和数组个数复验显式块，纹理区分可写。入口必须与字节中的名称和阶段一致。松散全局参数继续沿用旧表，未为其声称显式块契约。入口不使用的资源可以省去。指令变换按源符号扩展窄索引后在必要时位转换，常量折叠，普通模块跳过完整变换解析。检查范围不包含无界数组及复杂指针逃逸。

ninja-r3 重新链接 ShaderSpirvProbe、编译模块和 Vulkan 后端。chains-r2、nested-r2、layouts-r2 和 results-r2 均已复跑通过。新增的 rollback/Vulkan/mismatched.log 记录第二入口资源表不匹配，wrong-entry.log 记录阶段或名称不对应，reject.log 仍为原 04655；每次失败均检查库、清单和双语言输出不变。r2 双端 NestedShaderBindings 的详细日志保留全部像素。

## 恢复与标准构建

02:07 至 02:09 留下 project-r2 和 published-r2 的成功记录。11:44 接续，原 04:00 目标已过，未将中断时间计作构建用时。重新派两名独立复审者查最终产品与原始证据。第一次标准构建 build-std.log 在生成阶段拒绝静态库和插件共用目录的两套宏。build.py 对该插件只取 private 目录的两个编译单元，沿用原生成输出根和一致性防护。复审指出外部编译器若把元数据也替换成同一个顶点入口，旧的总数与成员检查仍可能接受。Vulkan 发布前增补候选数量与阶段、名称组合唯一性检查。该补强以代码复核为依据，原 wrong-entry 只替换字节。

复审核对了 12 份入库程序与捕获的字节、12 组离线夹具的 24 份摘要、240 次坐标结果。窄下标扩展为代码复核，动态夹具实测 32 位。入口检查不证明纹理维度与常量逐字段映射完全一致。

标准构建命令 build.bat --with-tracy --offline-fetch --no-configure，在已配置的 x64-relWithDebugInfo 上完成 CodeGen、原生、托管及前端构建，logs/build-std2.log 为 BUILD SUCCESSFUL。

最终版本使用 out/s12/regress.py 12 r3 复跑 22 项 GPUBackendTester 测试，各以 --backend vulkan 和 d3d12、--headless 10、--report 单独启动，CASCADED_LAYOUT_FIXTURES 指向 out/s8/rebuilt-r1。44 项结果及独立日志在 logs/results-r3.json 同目录，全部通过。TestNestedShaderBindings 双端原始绘制记录与 r2 一致。按第一轮相同命令以 --results out/s12/nested-r3 重跑独立发布、生成及三项回滚，均通过。

交付复审与实现复审均在核对最终 build-std2、nested-r3 和 results-r3 后支持归档。OpenSpec 单项严格验证通过。
