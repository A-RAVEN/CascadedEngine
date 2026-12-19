# S10 执行与验收记录

基线 10b682c。2026-12-19 22:52 开始，预计次日 01:15 前完成。共 9 项。使用当前 PC，已有两端 DLL、本地 .NET 8、MSVC、ShaderLibraryCompiler、独立项目 GraphBuilders 和 GPUBackendTester。无外部设备或登录。

## 前审与 r1 方案

- A 指出材质数组与缓冲内数组、同值与换位、同进程与两个单进程不能混淆。采纳独立材质哨兵、跨实例与父释放检查。B 指出仅比类型名、反射失败充当发布回滚、无关错误充当编译负例均不可靠。核对 S6 的 targetLayout、S7 的 ResolveShaderLayoutAt、S8 的 ValidateShaderBindingElements、S9 的 FrozenParameters 和现有 check_project_shader_parameters.py，确认需要补充下列覆盖。
- 清单 v1 保持原调用，v2 默认仅 C#，指定 nativeOutput 时同代生成 C++。两者来自同一按模块及使用路径规范化的逻辑声明，比较字段顺序、维数、资源和读写契约，允许目标物理差异。声明标识可复现，创建时精确比对所属库实例的完整逻辑契约。通过公开 ShaderStruct 与 SetParam 适配，定长下标、预解析序号，隐藏游标和偏移。工厂拼写和代理形态可等价。
- 合法夹具 Typed.slang 使用 scene.materials[0..2].albedo、scene.light.gain 和 scene.weights（结构化缓冲），均实际引用。C++ 在 TestShaderObjects 同进程两端同名库交错赋不同值，核实目标、版本、独立资源与兄弟元素、外实例拒绝不变。移动后销毁来源，保存子代理，检查实际对象。托管在无项目原生头的独立 GraphBuilders 用公开 SDK 经 TestGeneratedGraph 双端运行，保存子访问器后 Dispose 父，明确稳定拒绝或保活均可。两端均实际 SetParam，独立核查原生对象或录制快照各元素与数值，源改写后旧快照保持，越界拒绝。仅漏必用 materials[2].albedo 时提交前定位到字段与下标，补齐成功。保留动态对照。多维资源 multi/mixed 仅离线，不据此宣称可执行。
- 扩展项目检查，v2 默认无原生输出时 --check 与 .NET 编译，显式双输出的 MSVC 独立公开头与 .NET 正例，向结构化缓冲赋纹理的单点编译负例要定位到该赋值及类型。多模块乱序与不同工作目录检查字节和时间戳。覆盖双向手改、缺失/过期只读检查、标识冲突、目标失败保护，在首件替换后注入第二件发布失败，检查原件恢复、新件撤销。用两份样例清单 --check 和 build.bat --render-fixtures、build.bat 验证旧工厂与编译，复核日志。S11 承接跨布局批量上传，S13 承接完整双端集成像素。

A、B 已复核 r1 并放行。区分原生同进程证据与托管分别运行，托管必须启用 CASCADED_GRAPH_PROBE 和独立程序集。已通过 openspec validate generate-native-and-managed-shader-objects --strict。

### 构建诊断补充

build-r1 的 check_bindings.py 将非虚 ReadLogical 的 uint64_t 数值返回误判为对象句柄。原规则只采集 virtual，绑定面同时包含非虚公开方法。保留原始日志并扩展声明采集。按原口径同一类同名方法必须全部显式返回 uint64_t，检查非虚数值正例、混合指针及 shared_ptr 重载和嵌套类反例。其他句柄检查不变。

前审 A 建议补反序及全数值对照。B 举出带参数属性隐藏指针重载的误放行反例。采纳两项建议并保守排除无法识别的函数式前缀，核实两个顺序均拒绝，保留相同类全数值的通过对照。

补充方案 A、B 复审通过。

## 实施

v2 清单读取两份 targetLayout，按使用位置保留完整字段流与可复现标识，创建时在指定库、模块、根路径做字节级逻辑比对。新增 4 个方法进入生成 ABI，保留旧槽。字段访问器将预解析序号和数组下标交回所属对象，CB/PB 自动解引用，单值按实际矩阵主序读写。资源经现有 SetImage、SetBuffer、SetSampler 绑定，保留托管快照的凭据收集。扩展漏填错误的真实下标。原生代理引用共享所有者，托管子访问器在父 Dispose 后拒绝操作。

out/s10/logs/methods-r1.log 记录更新后的 53 个接口和 559 个槽。guard-r2.log 的 5 组守卫测试通过，syntax-r1 的 Main.cpp 和 ShaderParameters.cpp 通过 MSVC 语法检查。

## r2 互操作补充

实现复审发现动态字段与序号路径键不同，覆盖后可能仍检查旧凭据。生成路径保留字段名和已解析序号，原生逐段验证，托管凭据与动态入口共用按名及下标组织的子表。禁止以内部路径调用 SetStruct，以免跨链接错误记录所属者。创建时校验完整顶层 PB/CB 契约。
- 在 TestShaderObjects 的同一次真实编译中增加独立 Drift 库，Typed.slang 只把外层 ParameterBlock 改为 ConstantBuffer。先确认同名模块、根类型与结构体逻辑流相同、父容器不同，旧代码创建须明确报声明不一致，原库继续成功。拒绝内部路径 SetStruct，原值保留。
- GraphBuilders 用同一 scene 执行生成与动态两向覆盖，含数组子树 SetStruct 和持续链接改写。释放已被替换的资源后提交录制必须成功，原生快照核对最终纹理与缓冲。另令仍在使用的资源失效，应在录图前被定位，随后覆盖并成功。保留 r1 的漏项、越界、快照和失效子访问器。排除无关编译或加载失败。

前审 A、B 已放行 r2。另采纳同名嵌套 materials[1].materials.gain 的两端离线编译，独立检查两向覆盖的两份原生快照。失效定位通过共享同一 child 的第二父块在 Rast 时检查，严格匹配 Batch[0]、scene 和 GPUTexture。

### 首轮结果与修订

build-r2 成功，results-r1 两端 TestShaderObjects 和 generated-r1（--managed-only-project）均通过。project-r1 遇到 MSVC 环境的 Platform=x64 额外插入输出目录。显式以 AnyCPU 工程配置构建、保留 x64 运行目标后，project-r2 通过 .NET 与 MSVC 正负例、双文件故障回滚和无原生头编译。build-r3 暴露私有 Field 辅助方法对生成头不可用，已把它与 Child 作为公开的坐标构造方法，保留对象和键的内部访问限制。

## 交付证据

- out/s10/logs/build-r4.log 为 build.bat --with-tracy --offline-fetch --no-configure --render-fixtures，两个旧项目和 GraphBuilders 均完成编译。samplecheck-r4.log 为两份旧清单与 Typed/ShaderParameters.json 的独立 --check。旧 WindowsBase 版本警告仍在。
- MSVC 环境 python -X utf8 -B Tools/check_project_shader_parameters.py 的 project-r3.log 已通过。独立 .NET 和 MSVC 编译包含同名嵌套访问及 multi/mixed 的离线调用。Consumer.cs 第 14 行 CS0029、Consumer.cpp 第 13 行 C2679 明确定位纹理误赋结构化缓冲。加入 nativeOutput 不改原 C#，双向手改、顺序、时间戳、DXIL 失败、首件写入后第二件失败（旧件和新件）均有断言。多文件异常回滚不承诺断电事务。
- GPUBackendTester --test TestShaderObjects --backend vulkan 或 d3d12 --headless 10 均同时取得两个实例。见 results-r2、results-r4 和同名 detail.log。两端均先确认 Drift 仅外层不同，再拒绝旧声明。Shared 的纹理槽分别为 1 和 0，元素均为 3，快照 gain 依次为 19、45。两端各 22 份回归报告全通过。CoreTests 和 Tools/CodeGen/check_graph_records.py 见 core-r4、record-r4。
- python -X utf8 -B Tools/check_generated_graph.py --build out/build/x64-relWithDebugInfo --results out/s10/generated-r2 --managed-only-project 及常规夹具 generated-r3 均通过。分别在两个进程运行托管路径，检查到共享子表工作，两个原生快照均为 3、5、7 三个独立宽度，gain 0.375，缓冲 11 项。此处只读快照，不提交该测试图；其他图仍执行原 GPU 读回。托管同进程双实例属 S13。
- 实现复审已复核四处问题的修复。另确认 vcvars64 也能影响无原生头夹具的输出目录，为其固定同样的工程配置。

build-r5.log 记录 build.bat --with-tracy --offline-fetch --no-configure 成功。vcvars64 环境复跑 --managed-only-project，generated-r5 双端成功。

两位独立复审核对修订、绑定边界和原始日志后放行，验收复核逐份检查 44 份结果和 6 份生成录制报告。未使用全新配置，未将离线声明计作实际取样。
