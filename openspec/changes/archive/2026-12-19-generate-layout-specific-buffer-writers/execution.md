# S11 执行与验收记录

基线 cf98423，12 月 20 日 00:02 开始，预计 03:00 前完成 14 项。当前 PC 有本地 Slang、MSVC、.NET、Vulkan/D3D12 和 S10 实际独立托管工程。沿用现有离线配置，不需登录和外部设备。

## r1 前审与验证方案

A 提醒 LayoutProbe 原片元仅使用首条且未读矩阵，求和也掩盖错位。确认用独立逐字段字节对照、不同记录与边界哨兵，另备可绘制模块。Mesh3D 的 CPU 为行向量，Shader 使用 mul(M,v)。四阶变换矩阵依旧约定仅转换一次，其他矩阵按逻辑行列。比较旧字节工厂与新逻辑工厂、直接赋值的非对称矩阵，独立验乘积。常量块按有效大小写入，数组按嵌套步长定位。设计要求初始化填充，本方案选择零填充。
- CodeGen 从实际 targetLayout 生成双语言普通 CPU 记录、布局专用函数及强类型目标工厂。保留 v1 等价布局工程，单模块命令和项目命令遇合法差异均支持生成写入器。S10 multi/mixed 两份独立示例都叫 Root，同库若名称逻辑冲突必须显式分开或给独立测试模块去歧义，同时保留两个离线编译断言。检查真实 FieldDrift、篡改键、同尺寸不同布局、重叠/越界、旧输出保护、联合回滚。
- MSVC、.NET 编译并实际运行两条不同的 LayoutProbe，SPIR-V 160/112/144、DXIL 140/104/128；独立检查第二条、所有字段、非方阵及两侧哨兵。DXIL Tree items 与 constants 相同 CPU 类型，检查 156、212，内容 260、类型步长 272。用合法多维数组、bool、整数向量及非方阵逐元素验写入。分目标记录显式 8、16、32、64 位标量的真实反射能力，支持的宽度须运行写入验证，若目标本身未支持则保留原诊断，不据此声称 GPU 支持。对完全兼容的记录核对实际生成函数复用、一次整批分派及连续复制，不以耗时推断。
- C++ 在 TestShaderObjects 双实例，C# 在 GraphBuilders 双进程分别实际创建和 ScheduleData。目标按所属对象、库代际、资源字段、逻辑和物理元素契约选择，不能按 API 或大小猜。原生检查真实图内数据、源修改、顺序和子范围；测试跨实例、替换后旧缓冲、同尺寸不同逻辑或主序、非法容量与溢出、空批次。错误操作前后核对数据及记录，强类型空批次仍校验，旧显式字节仍可用且托管空跨度拒绝。MSVC 正例及擦除、错类型、旧 ScheduleData 和 AllocAndUploadBuffer 负例须指向正确调用，排除缺依赖。
- 托管以公开桥在图持有的区间写入，栈及切片在调用后覆盖。中途异常不得发布部分记录且能重试，既有视口生命周期夹具复核失效访问。检查托管写入器无跨程序集静态回调缓存，核对可卸载生命周期。通过 Tools/check_generated_graph.py --managed-only-project 验纯托管项目。运行 check_shader_parameters、check_project_shader_parameters、check_shader_compatibility、check_shader_layouts、构建含 --render-fixtures 与常规两种，保留旧工程与动态入口。S13 承接新伴随模块实际像素双端集成。

B 指出旧 moved_field 和 changed_major 同时与旧键或 S6 声明不符，保留原输入及定位，按不一致元数据拒绝。单独验证真实 ColumnMajor 通过、FieldDrift 失败，LayoutProbe 与 SceneColor 合并，Compatible 的 ProbeParameters 与 LayoutProbe 同名异义不得混合。擦除为原始资源后的重绑也检查真实契约。历史库另跑已有双端回归，不以发布检查替代。

### r1.1

两位均指出重试成功无法排除暂存未释放。补充所有者公开可查询的待提交上传字节数，检查中途抛错时确实进入过非空区，失败前后查询为零，原生复核暂存持有者、字节哨兵、阶段及提交记录序列，未发布的分配由唯一持有者销毁。失效视口通过实际过期别名调用强类型 ScheduleData，在触及原生预留之前必须触发与旧上传相同的过期诊断；以相同的有效目标和活动图成功对照，并核对拒绝发生在任何暂存及传输调用之前。对已失效别名不重新访问其原生存储。实际检查数组、容器和 span 的隐式模板禁用，保留普通顶点与显式上传正例。历史回归传入 CASCADED_LAYOUT_FIXTURES。multi/mixed 在同名负例外只重命名临时独立样例的根类型，保留原字段和编译正例。

r1.1 已获 A、B 复核放行。失效视口要求具体错误 Expired viewport graph or color。工件严格校验通过。

## r1.2 数值输入和实际脚本

具体数值覆盖用 LayoutProbe、Cases/data.slang、SceneColor、Compatible。每批两条异值记录，目标前后 13、17 字节 0xA5，Python 根据独立物理常数构造预期，检查全部字节。Tree 固定 416/416 和 200/260，DXIL CB 类型步长 272。Mesh3D 用两套非对称变换和 tint，实际旧工厂、两种新写法、行向量点乘独立对照。Compatible 的列主序布局应共用一个直接复制实现。混合记录含 bool、int3、uint、float2x3[2][3] 和列主序非方阵；按 int8_t、uint8_t、int16_t、uint16_t、half、int、uint、float、int64_t、uint64_t、double 单独实际反射结构，含负值、高位值。单端可反射的只验证真实支持侧并明确不能算两端，拒绝不明失败当作跳过。

补充两个原有 LayoutProbe 拒绝脚本的独立双记录运行，并保留伪造元数据拒绝。S11 运行时用 Probe.slang 同名声明，采用一条旧字节上传、两条 typed 数据、另一条旧上传检验顺序。两语言调用被测强类型入口。原生同进程换代与错绑，另以同尺寸不同主序/名称对照。实际失效别名以正常调用相同目标为对照。

r1.2 两位前审均通过。非对齐哨兵只用于字节视图。DXIL 260 表示独立 CB 内容长度，类型步长 272。宽度按实际支持目标取证，区分高低字及布尔真假。

### r1.3 补充图内矩阵检查

保持 r1.2 既有验收。额外复用同一对 ObjectData 非对称变换，在 GraphBuilders 中以 S11 前的旧版 SceneColor.SceneObject.Create 生成两个 80 字节记录，按原始字节 API 录到另一张图。再把同一对矩阵写入该图的 ProbeData.transform，第一条用新工厂，第二条直接赋值。两条记录独立从实际 holder 和 storage 读取前 64 字节，与原始输入按列提取的 16 个浮点逐项比对，配合离线同输入行向量结果。旧工厂冻结为兼容夹具，避免 S13 迁移影响。另核查真实生成的托管委托在实例释放后不依赖静态注册，避免引入托管项目卸载依赖。

## 写入器验收

本次证据保存在 out/s11。logs/parameters-r1.log、project-r1.log、compatibility-r1.log、layouts-r1.log 分别为四个既有 Python 检查的成功记录。双目标两条 LayoutProbe 经单模块与合并生成各自编译运行。保留 FieldDrift、篡改、重叠及注入失败保护。S10 多维资源仍为离线阶段。

check_shader_writers.py 初次遇到 DXC 明确报告 unknown type name 'int8_t'，故识别这项精确诊断并只在能产码的侧验写入。随后修复夹具的 C++ 整数后缀和 vcvars64 注入的 Platform。writers-r4/capture-mtxctz6l 包含工具输出、独立预期及每种语言的原始字节，logs/writers-r4.log 显示 MSVC、.NET 对照成功，含 13/17 字节哨兵、目标大小 ±1 和所有 padding。8 位有符号和无符号仅验证 SPIR-V 离线，16/32/64 位整数和半、单、双精度双端均通过。这不要求 GPU 支持对应窄类型。

r1.3 经 A、B 复核通过。强类型上传与旧上传实际图分别采用 160/140、80 步长。旧工厂取自 cf98423 的 Mesh3D 工程，原样保存在 Writers 兼容夹具。

## 上传与运行时验收

- build-r2 至 r4 使用 build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 成功。r1 绑定对齐检查不能识别内部暂存桥，改为核验两处 internal 签名及对齐后重建。record-r1 核对 51 条图命令及拒绝反例。GPUGraph 预留与提交仅供托管内部调用，公开 Span 桥不泄露指针。ShaderBuffer 按实例持有托管委托，图和原生缓冲均不缓存托管函数地址，销毁项目时无跨程序集注册地址需要释放。未宣称在任意用户外部强引用下可以强制卸载程序集。
- TestShaderObjects 双端启动各一次，均在同一进程校验两个后端。logs/TestShaderObjects-*-r1.detail.log 可见同布局库 2 → 4 换代、错绑拒绝、写入回滚及 160/140。MSVC 在夹具内用 requires 与正负 static_assert 编译实际可调用性，含 C 数组、std::array、vector、span、错类型、擦除、普通顶点和显式指针。
- Tools/check_generated_graph.py 两端运行，generated-r2 为常规项目，generated-r3 为 --managed-only-project。两轮都按独立预期检查两条真实图内矩阵、上传夹心顺序和整段填充，故障注入能观察 0/320/0 和 0/280/0，栈数据清零后字节保持。保留原有三张逐字节图像核验。Tools/check_viewport_lifecycle.py 在 viewport-r1 的两种后端、离屏及窗口均通过，活动图回调一次，失效别名零次，旧入口和新入口同为 Expired viewport graph or color。

### r1.4 实现复核补充

复审提出两个可重现的编译约束缺口。保留原正反例，追加 MSVC 调用可行性断言，要求对普通句柄拒绝 vector<array<ProbeData,2>> 和 span<ProbeData[2]> 的旧上传及旧分配上传，普通顶点数组仍通过。直接作为记录的等分量向量与矩阵按形状区分，2×3、3×2、4 分量向量与 2×2 矩阵的错型批次不能传给对方。保留原 struct 内部 std::array 字段用法。

r1.4 另补既有同名冲突断言。v1 合并 SceneColor（class 为 ProbeData）与 LayoutProbe（含同名 ProbeData 数据类型）时必须给出 ProbeData 标识冲突诊断，保留先前合法代码及时间戳。

r1.4 进一步将原生 ShaderLayoutContract::Validate 的非空值对齐和 MatrixPitch 检查同步到生成器。单模块分别把一端 axes 的 alignment 置为 0、null、matrixStride 改为实际值加一，应定位 axes 与对齐或间距，并验证旧文件保持。

r1.4 双方复核通过，使用真实 ShapeInputs 生成的四个工厂静态断言，结合重载可行性正反例。

### r1.5 入口一致性

验收复审发现单模块旧分流遗漏合法同布局 bool 和不同资源类别的 Data。保持相同 r1.2 数值及调用，双端均可生成的 Data、Mixed、Width_* 的 C# 侧改用实际单模块 CLI 输出编译和同一批逐字节检查。保留 Mesh 和 Compatible 的旧兼容检查、新写入器独立验收，以及仅支持一端的窄类型检查。补 v1 Compatible+LayoutProbe 同名逻辑冲突，不更改原重名/重叠反例。核验同一目标投影中已有的对齐、记录名、资源和访问与 targetLayout 一致，矛盾则拒绝。

r1.5 前审双方放行。使用独立文件作为完整单模块 CLI 输出，不拼接同名 C# writer。

## 交付复审与终版验收

第一次实现复审发现，嵌套容器可擦除内部记录标记，等分量的独立向量和矩阵丢失形状，合并旧出口时未预留类名，部分损坏对齐未拒绝。按 r1.4 修正递归判定、独立类型、标识和原生对齐/间距规则。验收复审指出同布局 bool、嵌套常量块仍可能被单模块旧入口拒绝，按 r1.5 修正分流和同一端投影交叉检查，双端有效的新类型用实际 CLI 产物完整编译。

终版 build-r5 含 render-fixtures，build-std 为常规 build.bat --with-tracy --offline-fetch --no-configure，两者 BUILD SUCCESSFUL。中断后逐个核对 out/s11/logs 内 results-r6.json 共 44 项，22 项各启两端，退出码、唯一用例名和 pass 状态均符合。generated-r6、generated-r6managed 和 viewport-r6 通过两端图录制、纯 C# 工程和四组视口。project-r6、parameters-r6 通过含真实形状工厂 MSVC 静态断言及篡改反例。writers-r6/capture-budtjk86 的 38 组原始预期和两端语言写入已比较，保留 DXIL 两种 8 位不支持的诊断。

### r1.6 顶层常量块回归

实现复审指出 ParameterLayout 只为 ParameterBlock 导出 layoutKey。单模块分流仅对该类校验键，ConstantBuffer 使用同一目标的投影核对。新增临时 LayoutProbe 副本，保留全部原始声明，另加顶层 ConstantBuffer<Factor> zFactor，片元结果乘 zFactor.gain，双端单独反射两类顶层声明，检查常量块无 layoutKey；命令行生成并编译，用既有 check_translated 两条记录偏移和字段值断言。保留原样例和原拒绝断言。

r1.6 两位复核通过。zFactor 排在 probe 后面，保持原有两个写入器的编号。

验收复审核对 r1.4、r1.5 终版改动及两种构建、r6 真实证据，无未解决验收项。r1.6 的 parameters-r7.log 有两次 160/140 两条记录通过和顶层 ConstantBuffer 组合成功标记。project-r7.log 的 v1/v2、错型编译及回滚均通过。

r1.6 实现复核通过，原四项及顶层常量块误拒绝均已修复。zFactor 验证范围为生成和编译，未用它进行 GPU 绘制。
