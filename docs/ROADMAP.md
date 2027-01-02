# CascadedEngine 路线图

> 这份文件只回答两个问题：**现在处在哪个阶段**、**接下来沿哪些阶段到达产品目标**。
> 进度以 `openspec/changes/<change>/tasks.md` 为准，日常欠账见 `docs/backlog.md`。
> 影响既有验收结论的全仓审计发现按编号列在本页，便于追溯到整改 change。

**最后更新**：2027-01-01
**维护规则**：见 `CLAUDE.md` 的「文档维护」一节

---

## 一、定位

已确证的技术定位（`docs/architecture.md` 概述原话）：

> CascadedEngine 是一个多后端渲染引擎，采用可插拔的图形后端架构。引擎使用 Render Graph (GPUGraph) 架构进行帧编排，支持 D3D12 和 Vulkan 两种渲染后端。

**长期目标是兼顾易用性、数据驱动性能和模块化的通用游戏引擎。** 开发者可以在编辑器里配置对象，用 C# 编写单个对象的行为，也可以用系统批量处理同一份组件数据。工程按需组合官方和第三方包，两者使用相同的扩展入口。

**核心保持精简。** 核心统一类型标识、数据访问规则、任务调度和模块生命周期。场景、Transform、渲染管线、物理和编辑器扩展优先由包提供。工程在构建时选择依赖，模块在初始化时注册能力，逐帧执行尽量直接批量访问数据。ECS 目前保留为可选包，后续依据更多玩法负载评估存储布局。

**首个产品里程碑**是让使用者能导入资源、创建并保存场景、编写 C# 脚本、试玩并导出独立游戏。C++ 负责原生执行、GPU 资源和同步，C# 承载高级渲染概念、游戏脚本与编辑器服务。下一轮工作见[近期开发顺序](#近期开发顺序)。

---

## 二、阶段

阶段划分的依据不是规划，是从已发生的事情里归纳：凡是「一组 change 共同完成同一件事」，就记成一个阶段。

### 阶段 1：双后端可用（已完成）

目标：Vulkan 后端能完整执行 GPUGraph 的所有 Pass 类型，与 D3D12 同级。

依据：`docs/vulkan-backend-alignment.md` 的 Phase 1（7 项）与 Phase 2（4 项）全部标「✅ 已完成」，该文件同时记录了 6 次关闭事件（2026-05-01 至 2026-05-11）。

### 阶段 2：C# 脚本通路（已完成）

目标：托管侧能加载、能调引擎接口、能建出肉眼可见的窗口。

链路是六个 change，按归档日期排：

| 顺序 | change | 归档 |
|---|---|---|
| 1 | `csharp-bindable-surface` | 2026-10-18 |
| 2 | `csharp-hostfxr-bootstrap` | 2026-10-18 |
| 3 | `csharp-bindings-generator` | 2026-10-20 |
| 4 | `binding-stub-and-shapes` | 2026-10-25 |
| 5 | `csharp-window-creation` | 2026-10-25 |
| 6 | `csharp-visible-window` | 2026-10-26（10/10） |

产物是五份能力规范：`csharp-host`、`csharp-bindings`、`csharp-bindable-surface`、`csharp-window-runtime`、`csharp-script`。

### 阶段 3：收尾（已完成）

| 项 | 状态 | 位置 |
|---|---|---|
| 双后端逐 Pass GPU 计时（[遮挡及统计范围补审](design.html#history-a12)） | 11/11，2026-11-01 已归档 | `openspec/changes/archive/2026-11-01-vulkan-gpu-queries/` |

本阶段另外完成的两项：

- **IMGUI 字体改 RGBA32 + identity swizzle** —— 14/14，2026-10-26 归档到 `openspec/changes/archive/2026-10-26-fix-imgui-font-whitebox/`。因果判据：把采样视图加回 `SingleChannel(eR)`，vp0 白像素从 97 变成 233。
- **后端对齐 Phase 3 的 `RunTestCode`** —— 复核为「不是差距」，无需实现，见下注。

> RA-11 已从接口和 D3D12 后端移除此空钩，以下为历史复核。
>
> **「RunTestCode」为什么不是差距**（2026-10-26 复核）：
> `Interface/RenderInterface/header/CRenderBackend.h` 的基类是 `virtual void RunTestCode(){};` 空实现；
> `D3D12RenderBackend/private/RenderBackend_D3D12.cpp` 的 override 函数体 **40 行全是注释**，一句活代码也没有；
> 全仓 **0 处调用**。两边都空，谈不上「Vulkan 缺这一项」。
> `docs/vulkan-backend-alignment.md` 第 68 行写的「D3D12 已实现 / Vulkan 未实现」，把「有一个 override 壳子」当成了实现。

---

## 三、通往产品目标的后续阶段

以下阶段均为方向。阶段 4 的五个 change 均已归档（第二个 11/11，2026-11-03 归档到 `openspec/changes/archive/2026-11-03-csharp-render-backend-triangle/`；第三个 11/11，2026-11-04 归档到 `openspec/changes/archive/2026-11-04-csharp-render-shader-constants/`；第四个 10/10，2026-11-04 归档到 `openspec/changes/archive/2026-11-04-csharp-render-structured-buffer/`；第五个 12/12，2026-11-04 归档到 `openspec/changes/archive/2026-11-04-csharp-render-texture-sampling/`）；除这五个之外，其余内容**尚未立 OpenSpec change**。编号表达目标依赖，不代表已批准的任务清单，也不要求所有工作严格串行。

### 阶段 4：C# 渲染闭环（已完成，2026-11-11 认定）

目标：以现有 GPUGraph 为底层执行接口，让 C# 能创建所需资源、设置着色器参数、构建并提交图，再由 C++ 完成原生执行、同步与呈现。相机、材质、灯光等高级概念优先在 C# 引擎框架中组织，不在首版另建一套 C++ 高层对象体系。

依据：直绑批 `csharp-native-direct-binding`（原生五类+WindowHandle+GPUBuffer 直绑、`IScript*`/`CScript*` 桥整体退役、糖层承接脚本面，22/22+返工，归档 `openspec/changes/archive/2026-11-09-csharp-native-direct-binding/`，提交 `498969e`）与命名空间对齐批 `csharp-bindings-namespace-alignment`（C# 绑定镜像 C++ 限定名、废除同短名拒绝，16/16 含返工，归档 `openspec/changes/archive/2026-11-11-csharp-bindings-namespace-alignment/`，提交 `990bf55`）落地后，C# 已能创建资源（含后端持有的缓冲/纹理）、按编译元数据设参数、构建并提交图，两后端 16/16 用例全绿——目标达成。L86 所列"其它 GPU 后端接口的 C# 绑定（多阶段图、计算、读回、GPU 查询）"仍为未立项方向，不影响本阶段完成认定。

建议按先后衔接的 change 推进；第一个已归档到 `openspec/changes/archive/2026-11-02-csharp-render-binding-foundations/`（16/16，2026-11-02），第二个已归档到 `openspec/changes/archive/2026-11-03-csharp-render-backend-triangle/`（11/11，2026-11-03），第三个 `csharp-render-shader-constants`（着色器常量参数通道）**已于 2026-11-04 实施完成 11/11 并归档到 `openspec/changes/archive/2026-11-04-csharp-render-shader-constants/`**，第四个 `csharp-render-structured-buffer`（结构化缓冲参数通道）**已于 2026-11-04 实施完成 10/10 并归档到 `openspec/changes/archive/2026-11-04-csharp-render-structured-buffer/`**，第五个 `csharp-render-texture-sampling`（纹理与采样参数通道）**已于 2026-11-04 实施完成 12/12 并归档到 `openspec/changes/archive/2026-11-04-csharp-render-texture-sampling/`**：

| 顺序 | change 方向 | 阶段结果 |
|---|---|---|
| 1 | C# 渲染绑定的生成器与句柄基础能力 | `CodeGen.exe` 能投影首个切片所需的数据记录、枚举与标志位、名称与路径值、字节数据；智能指针实参与跨接口资源句柄具备完整转换、类型校验和失效规则。 |
| 2 | C# 简单三角形纵向切片（已归档到 `openspec/changes/archive/2026-11-03-csharp-render-backend-triangle/`，11/11，2026-11-03） | 通过窄纯虚适配面以句柄建图与提交，原生线程调度器留在引擎内部；由 C# 构建并提交的简单三角形在 D3D12 与 Vulkan 上均通过原生真实像素检查。 |
| 3 | C# 着色器常量参数（已归档到 `openspec/changes/archive/2026-11-04-csharp-render-shader-constants/`，11/11，2026-11-04） | C# 能按编译元数据创建参数结构、按字段名写 `float3`、按数组下标挂子结构并把结构按块名绑到既有 pass；全部无效输入在适配层被拒绝；常量色三角形在 D3D12 与 Vulkan 上通过原生真实像素检查。 |
| 4 | C# 结构化缓冲参数（已归档到 `openspec/changes/archive/2026-11-04-csharp-render-structured-buffer/`，10/10，2026-11-04） | C# 能按字段名把图内已登记的结构化缓冲绑进参数结构，字段级校验当场做、缓冲名在提交时按本图解析；字段未写、缓冲名不在本图、含缓冲字段的子结构都在进入后端执行前被点名拒绝；结构化缓冲驱动的三角形在 D3D12 与 Vulkan 上通过原生真实像素检查。 |
| 5 | C# 纹理与采样（已归档到 `openspec/changes/archive/2026-11-04-csharp-render-texture-sampling/`，12/12，2026-11-04） | C# 能一次调用创建 RGBA8 纹理（创建 + 上传 + 转采样态），按元数据把纹理与采样器绑进参数块，用位置 + 纹理坐标顶点流提交；纹理字节驱动的采样色在 D3D12 与 Vulkan 上通过原生真实像素检查。 |

前四个 change 均已归档，第五个（纹理与采样）也于 2026-11-04 实施完成 12/12 并归档到 `openspec/changes/archive/2026-11-04-csharp-render-texture-sampling/`。后续方向还包括**其它 GPU 后端接口的 C# 绑定**：按现有后端测试与产品需要，分批覆盖多阶段图、计算、读回和 GPU 查询等能力。上述后续方向均尚未立 OpenSpec change，需分别明确接口范围、资源所有权与可失败的验收，不代表通用渲染框架已获批准。首个切片与未决问题见 `docs/notes/006-csharp-render-backend-binding.md`。

排期后续方向（用户 2026-11-04 提出）：在绑定批次照现有窄接口形态跑通之后，要把**合并 C++ 端渲染接口**提上日程——现在 C++ 侧是两层并行的接口面（原生 `CRenderBackend`/`GPUGraph` 与手写的 `IScriptRender*` ScriptBridge 适配层），目标是合并为一致的 C++ 接口面，且合并后必须保证 C++ 端的易用性不下降。该方向已立 change `openspec/changes/archive/2026-11-06-render-interface-merge/`，2026-11-05 完成机械层合并（登记表/函数表生成、手写分派与手抄表退役，15/15 验证）；**同日用户两次裁定该成果不合格**：其一，"我的合并 interface 的要求就是合并 IScript 和原本的 CRenderBackend"，只并机械层是打折扣；其二，判据的出处是 CodeGen 的定义性要求（用户原话逐字）："我对codegen的要求就是在不牺牲c++接口易用性的前提下直接生成C#binding，你现在写这些iscripting就是在妥协"——`IScript*`+`CScript*` 适配层本身就该退役，原生接口是唯一绑定来源，跨界形状问题由生成器能力补齐（`std::span`、序列化记录、参数注入、错误通道），组合便利按阶段 4 目标既有约定留在 C# 侧。该 change 的机械层成果（登记表/函数表生成、手写分派与手抄表退役，15/15 验证）已于 2026-11-06 归档到 `openspec/changes/archive/2026-11-06-render-interface-merge/`，作为后续直绑批的底座；字面合并与适配层退役由后续批承接（见下一条与 `docs/backlog.md` 直绑批账），本段裁定原文不改。

排期后续方向（用户 2026-11-05 提出，**优先级最高，排在剩余绑定批次之前**）：**废除手写接口编号**。现状 `CA_BIND(编号)` 要求写接口的人自己填一个数字，用户裁定这违背 CodeGen 服务易用性的初衷（原话：这种要用户自己手写意义不明的 ID 的东西就是狗屎）。目标方向：标注回归无参 `CA_BIND`，人只声明"这个接口要绑"；编号历史改由一份锁文件承载（编号 → 接口限定名），已有名字保持原号、新接口自动取下一个空号、删除与改名退役，对账不符构建必红，期望表与 README 编号表由锁生成——具体机制设计立批时定，本段只钉方向与优先级。该方向已立 change `codegen-native-binding-prereqs`（编号锁文件 + 原生形态直绑能力），2026-11-06 授权执行、18/18 完成（两后端 16/16、CoreTests 23/0、基线 96 产物逐字节不变），2026-11-08 归档到 `openspec/changes/archive/2026-11-08-codegen-native-binding-prereqs/`（归档时按 §3 补写了增量缺的 REMOVED 旧编号条，对照见其 tasks.md 修订记录第 17 条）；直绑+退役批随即立项，开工输入=其 `evidence\原生头投影快照.txt`（见 `docs/backlog.md` 直绑批账）。

排期后续方向（用户 2026-11-09 裁定，**最高优先级，排在所有未归档绑定批与后续批之前**）：**C# 绑定命名空间与 C++ 对齐、废除"同短名拒绝"判据**。现状生成器把全部托管绑定类发进一个平铺命名空间 `Scripting.Generated.Bindings`，公开身份链（锁文件短名列、登记表常量、C ABI 槽名、审计表、判据族）以接口短名为准；批 A 由此立了"两个命名空间存在同短名接口⇒生成期非零退出"的判据（`csharp-bindings` 主规范 L350-352）。用户裁定该判据是代理自定、不符合要求：C++ 里跨命名空间同名接口是正常写法，生成器拒绝等于牺牲 C++ 接口易用性，违背 CodeGen 定义性要求（用户原话："我对codegen的要求就是在不牺牲c++接口易用性的前提下直接生成C#binding"；"这个规范是你定的不是我定的，而且明显不符合我的要求"；"要改记到RoadMap里，最高优先级"）。目标方向：C# 侧按 C++ 完整限定名分层镜像命名空间（如 `Scripting.Generated.Bindings.GraphicsBackend.GPUGraph`），身份链全链改用限定名、短名只作显示名，跨命名空间同名接口成为合法常态而非构建期拒绝；该改造同时迁移现有全部已绑接口的 C# 命名空间与引用方（糖层、宿主、`using`、判据族）。**已兑现（2026-11-11）**：change `csharp-bindings-namespace-alignment` 16/16（含 `CreateGPUBuffer` 返工）完成并归档（提交 `990bf55`），跨命名空间同名接口实测各自成面，旧"同短名拒绝"判据已从主规范废除。

### 阶段 5：游戏运行时基础

目标：补齐资源导入与引用、序列化、场景与实体组件、层级变换、时间与输入，以及 C# 脚本注册、挂载和生命周期。向游戏脚本提供由引擎调度的 C# 任务接口，支持玩法计算、逻辑更新和渲染数据准备。接口须明确任务归属哪个场景、哪些操作可在工作线程执行，以及结果在哪个线程生效。完整 ECS 后置。

可选 ECS 包已验证实体访问、批量查询和场景任务。下一步以 3D 游戏为优先方向，先打通工程组件的声明、场景存盘和编辑。游戏决定将哪些数据转换为 ECS 组件或物理对象。世界存档与完整调度方案留待实际玩法验证。[ECS 框架设计调查](ecs-design-survey.md)

**场景 Hierarchy 与 Transform 解耦。** 编辑器可用文件夹和排序组织对象，分组随场景编辑数据保存。把灯从一个文件夹移到另一个文件夹，只改变它在面板中的位置；把灯挂到电梯上，才建立运行时空间跟随关系。随宿主销毁、随预制体实例化等行为由各自的归属规则决定。后续按实际玩法引入运行时关系，首个网格摆放与存盘流程可直接使用实体自身的 Transform。

阶段结果：C# 脚本能够操作场景对象，场景能够保存和加载，资源与脚本生命周期能够形成一致闭环。

**2026-12-12 补充。** 场景策略继续由 C# 组织。阶段 4 验证了绘制闭环，后续审计发现 Pass、Batch 和 Draw 的构造语义尚未完整投影。近期重新开放绑定层和原生图录制的改进，见下方开发顺序。

2026-11-11 口径澄清（用户裁定，沿用阶段 4 既定原则"高级概念优先在 C# 引擎框架中组织"）：本阶段所列模块——场景/实体/组件、序列化、脚本生命周期、每帧场景→图翻译——**全部是 C# 框架层代码**，坐在阶段 4 已完成的全量原生直绑表面（8 接口 + 糖层）之上，**不依赖任何新 C++ 能力**；C++ 引擎层与绑定层对本阶段视为已齐。仍成立的边界只有跨语言对象身份与所有权（场景引用原生纹理/缓冲），已由对象句柄表与编辑器对象编号机制覆盖。推论：阶段 6 编辑器首切片（窗口属性面板）被编辑对象用现成窗口表面即可，不依赖本阶段场景模型。

**场景首切片已落地（2026-11-22）**：change `csharp-scene-foundation` 14/14 完成并归档到 `openspec/changes/archive/2026-11-22-csharp-scene-foundation/`（提交 `664d664`）——C# 场景框架（`Scripting/Managed/Scene/`）：Scene/Entity/Transform/MeshRenderer 模型（实体持久 uuid）、手写 System.Text.Json 序列化（formatVersion=1，Load 只验格式、资源存在性渲染期校验、按名持久化不存句柄）、SceneRuntime 生命周期（UserScript.OnStart/OnUpdate + Host.Tick 下传 dt）、每帧场景→图翻译（Transform+内联三角形，按 ShaderPath 分组）。新主规范 `openspec/specs/csharp-scene/spec.md`（5 要求/12 场景）+ `csharp-script` RENAMED+MODIFIED（入口扩生命周期，原 5 场景保留+4 新）。验收：两后端 19/19、序列化往返 54 字段零差异、两档红态可失败、截图视觉验收（交互窗口蓝底红三角）、既有 18 与基线零差异、绑定基线 0/0/0、codegen 77 份逐字节不变；顺带修 editor 批 1.11 遗留静态页判据 CWD bug。**定位（2026-11-22 与用户厘清）**：场景不是引擎核心概念，是叠在核心（渲染图/实体组件/资源身份）之上的"可编辑可存盘对象集合"包装层；首切片把它做成显式 Scene 容器是偏重选择，后续可弱化为"实体集合快照"。本切片只做最小（无父子层级/相机/任意网格/材质/真 ECS），那些是阶段 5 后续。

排期后续方向（用户 2026-11-11 指示记入）：**I/O 与资源管理层的正确性基础**。现状三层（`Interface/IOManager` 批式读写接口 → `IOManager_FS` 实现 → `GeneralResources` 资源注册表与导入）有两类地基级缺陷：其一，读越界与文件打不开被静默吞掉（`IOBatchImpl::Read` 越界直接 `return`、读任务打不开文件无错误通道）；其二，流式反序列化无边界检查（`CodeGenSerialization.h` 读对象流式分支无条件返回成功，`TResource::Deserialize` 又忽略 `deserialize` 的返回值——截短或损坏的资产文件会静默把垃圾灌进 `ShaderLibrary`）。切法从小到大、各自独立可验：先做 I/O 错误通道与资源反序列化边界检查——**已兑现（2026-11-17）**：change `io-error-channel` 14/14 完成并归档到 `openspec/changes/archive/2026-11-17-io-error-channel/`，新主规范 `openspec/specs/io-error-channel/spec.md`（三要求八场景）生效；六条失败判据红绿闭环、两后端全量各 17/17、生成物逐字节不变。第二项 `CACore/header/FileLoader.h` 同族静默失败修复**已兑现（2026-11-21）**：随合并批 `failure-visibility-hygiene`（14/14，归档 `openspec/changes/archive/2026-11-21-failure-visibility-hygiene/`）完成——三函数失败抛 `cacore::file_error` 点名路径（零活跃调用方，语义由 CoreTests 钉死），新主规范 `openspec/specs/fileloader-error-channel/spec.md` 生效；同批另完成 tester 输出卫生（test_output 跑前清日志保留 json/png、capture 误用/越界警告，主规范 `openspec/specs/tester-output-hygiene/spec.md`）、绑定产物闸门精确文件名（`csharp-bindings` 主规范同步）、spin_check 按 change 定位与过期文档路径修复。2026-12-17 的 I1、I3、I4 已实现相同内容免重写、文件批同步直调和单次解码内复用文件流。I2 证明单独移走文件会被旧登记重建。自动清理仍需先解决来源记录、发布代次和外部编辑保护。资源身份与依赖记录另行设计。定位：I/O 批处理与导入器属引擎核心，留在 C++；"哪些资产存在、谁引用谁"的登记策略未来可按本阶段口径澄清的同原则坐 C#；若 C# 脚本需加载贴图/网格，`ResourceManagingSystem` 是后续绑定接口的候选——这是该模块与阶段 5 的真实接口点。

排期后续方向（用户 2026-11-23 裁定「按你建议的来」，已立 change `csharp-resource-asset-foundation`）：**C# 资源资产层地基**。前两批（`csharp-reverse-interface-binding`、`resource-importer-refactor`）把机制做完（对称工厂 + 拉取式导入器 + 反向绑定），但真实资产仍只有 ShaderLibrary——贴图/网格进不来、C# 脚本加载不了资产。本批方向：① 宿主层加一个 C# 可调的**注册表窄面**（工厂注册/资源新建/查询/释放/落盘/路径查询；资源注册表本体与所有权规矩不动，GeneralResources 核心零改动——窄面坐宿主层，因为跨模块句柄解析能力本来就在那里）；② C# 定义贴图/网格资源类型（继承反向基类 ResourceBase、持字节数据、自定义序列化格式）与工厂；③ **C# 自读加载**（读文件→解析→经工厂新建→填数据；替换语义与导入器管线同构），不走引擎 Deserialize 路径。渲染消费走现有正向绑定（CreateGPUTexture + 图内缓冲绑定）。明确不做：反向 Deserialize（IOBatch 问不到剩余长度，另立批）、C++ 贴图/网格类型、PNG/OBJ 等源文件导入器（机制已就绪，另立批）、内容哈希身份/异步加载/热重载。**已兑现（2026-11-23）**：change `csharp-resource-asset-foundation` 22/22 完成并归档到 `openspec/changes/archive/2026-11-23-csharp-resource-asset-foundation/`——宿主层门面 `cs_script::IResourceRegistry`（九方法、错误通道 1001/1014、同路径守卫）+ C# Texture2D/Mesh 资产（CATX/CAMH 格式）与自读加载（先解析后释放，失败不毁旧资产）+ 渲染消费两后端真实像素过；生成器两处受控扩展（1014 作用域错误码、字符串两段式返回带参，既有产物逐字节不变）；新主规范 `csharp-resource-registry`（6 要求/18 场景）+ `csharp-asset-layer`（6 要求/13 场景）；基线 218→221，各接口产物逐字节不变、聚合差异逐处指认。

### 阶段 6：网页编辑器闭环

目标：网页负责编辑器界面，C# 编辑器服务负责命令、事件、选择、撤销与编辑器对象编号，C++ 保留原生视口和引擎状态。编辑器接口与游戏脚本接口分开，资源导入、场景编辑和 GPU 诊断逐步接入同一工作流。

阶段结果：使用者能够通过网页界面操作真实引擎状态，完成资源与场景编辑，并保留原生 Vulkan/D3D12 渲染。架构与首个窗口属性面板切片见 `docs/notes/005-web-editor.md`。

**首切片已落地（2026-11-22）**：change `editor-window-panel` 22/22 完成并归档到 `openspec/changes/archive/2026-11-22-editor-window-panel/`（提交 `2ead9b0`）——单窗口分栏壳（左原生 scene view 视口 + 右 WebView2 属性面板）、本机 HttpListener/WebSocket 编辑器服务（监听线程/主线程边界、对象单调编号 + 轮询失效、协议 v1、命令级撤销）、EditorWeb 纯 TS+Vite 前端、两后端 Readback 扩 Backbuffer 呈现前受控读回（resource-readback 规范 MODIFIED，零接口签名改动）。验收：两后端 18/18 + 默认关 17 用例与基线零差异 + 绑定基线 0/0/0 + codegen 77 份逐字节全同 + **截图视觉验收**（真面板 + scene view 绿底红三角 + 协议改标题生效；视觉验收抓出并修复面板静态根 bug）。新主规范 `openspec/specs/editor-window-panel/spec.md` 生效。后续切片（多对象编辑、场景编辑、GPU 诊断、复杂视口合并）尚未立项；资产浏览器已立项（见下段）；场景编辑依赖阶段 5 的 C# 场景模型与序列化。

**资产模型方向（2026-11-23 探索收敛，约束资产/编辑器/打包各批）**：资产分三阶段——① 源文件（DCC/源码）→ ② 编辑器资产（导入/编译产物，引擎可用）→ ③ 运行时资产（按平台 cook，②+平台设置的纯函数，永不手改，阶段 7）。**编辑器浏览 ②**；② 取 **Unreal 式共享真相**（改源的人导入、其余同步），**拒绝 Unity 式每机全量重导入**（用户明言吃过亏），前提是导入确定性 + 内容哈希增量（身份重设计批）。资产分两类：**代码型**（shader/C#）= 源→程序集（shLib/dll，Slang module 与 C# assembly 同构），浏览源、存储程序集；**数据型**（贴图/网格）= 源→处理载荷。**资产 = 导入单元（身份根），物理文件是 manifestations**，映射 N↔M 双向（代码 N 源→1 程序集；模型 1 源→N 衍生物 LOD/proxy/impostor/光追加速几何体）；浏览器主节点是资产而非裸文件，经**按种类注册的显示提供者**投影（程序集展开/衍生物归组/缩略图），溯源元数据是分组 UX 的承重墙。**USD 不进**（平台级依赖 + 第二套渲染架构，对当前规模太重；将来顶多当 ① 交换格式，组合思想供场景层借鉴）。

**资产浏览器已落地（2026-11-24）**：change `editor-asset-browser` 17/17 完成并归档到 `openspec/changes/archive/2026-11-24-editor-asset-browser/`——**底部通栏独立资产浏览器 dock**（用户裁定取惯例布局：单壳窗口三分区＝场景视口左上 + 对象检查器右上 + 资产浏览器底部通栏，第二个 WebView2 控制器加载独立页面 assets.html，dock 高默认 240 且 `CASCADED_EDITOR_DOCK_HEIGHT` 可配；为将来多窗自由 dock 铺垫，自由 dock/拖拽调高留后续 dock 框架批）。只读浏览资源根下 ② 文件（路径/种类/大小/修改时间/已注册 + 刷新 + 空根空态），协议 v1 加法扩展（list-assets/assets-changed/AssetEntry/E_ASSET_ROOT，MODIFIED editor-window-panel 封闭枚举 + 三分区壳，PROTOCOL.md 为先），显示提供者抽象资产中心落地（v1 默认一文件一条目，核心 IResource 不动），不新增原生接口（复用门面 13）。验收：两后端 22 同进程与基线零差异 + 独立用例两后端过 + CoreTests 26 + 绑定基线 0/0/0 + **截图视觉验收**（CapturePreviewAsync 不前置抓窗，5 行五列正控 + 空根空态 + 刷新 5→6；用户明令禁止前置窗口已记 AGENTS §2）。新能力规范 `openspec/specs/editor-asset-browser/spec.md` 生效（5 要求/14 场景），`editor-window-panel` 规范 MODIFIED（协议 + 三分区壳）。生长路径：v1 文件列表 → v2 shLib 程序集展开（需 slang 反射 + 源映射）→ v3 dll 提供者 + 缩略图；溯源/身份链是 v2 前提。

**代码型源文件显示 + 条目极简已落地（2026-11-25）**：change `editor-code-source-display` 14/14 完成归档到 `openspec/changes/archive/2026-11-25-editor-code-source-display/`——**代码型资产隐程序集显源文件**（shader-library 隐 shLib 显 .slang 源、csharp-script 隐 dll 显手写 .cs），显示提供者按**类型+路径**注册（资源类型自决展示），shader 源映射**从 shLib 字节读实际编译源路径**（PathHash 序列化即字符串），提供者纯投影（IO 主线程）、浏览器忠实渲染（含缺源/虚拟条目）。**用户裁定条目极简**：AssetEntry 只剩 **path+kind 两字段**，删 sizeBytes/modifiedUtc/registered/children/nodeId（审计标准「代码里只有用户要求的设计 + AI 幻想，没要求过的就是幻想」），dock 两列（路径/种类）；源条目路径相对工程根（数据型相对资源根），PROTOCOL 三处镜像。验收：TestCodeSourceDisplay 8 条 + off 差分 + 源根非法红态 + 两列截图视觉 + 22 用例零差异 + CoreTests 26 + 基线 0/0/0。新能力规范 `openspec/specs/editor-code-source-display/spec.md` 生效，`editor-asset-browser` 规范 MODIFIED（dock/协议/显示提供者/视觉四要求改极简两字段）。**显示模型确立：提供者全权决定显示内容，浏览器忠实渲染，不强加固定元数据字段**。

**自由 dock 编辑器方向（2026-11-24 立项探索，原生网页方案）**：当前「原生壳嵌网页子窗」三分区适合固定分区、不适合自由 dock（布局写死、每面板独立子 HWND）。下一编辑器方向取**原生网页方案**——网页全窗 + 网页侧 dock 框架（拖拽/页签/浮动/多窗/布局持久化）+ 原生渲染合成进网页（路线 A 共享纹理 / 路线 B 透明叠层）。协议/服务层不变。最大不确定项是原生渲染进网页（Vulkan↔WebGPU 互操作），故**先做最小 spike 验证渲染进网页（D3D12 优先），跑通再立完整 dock 框架 change**。设计笔记 `docs/notes/008-free-dock-editor.md`（种子，待 spike 后转 proposal）。

**渲染进网页 spike 已落地（2026-11-24，双后端）**：change `editor-web-render-spike` 15/15 完成归档到 `openspec/changes/archive/2026-11-24-editor-web-render-spike/`——单全窗 WebView2 原型窗（复用编辑器宿主设施 + 独立进程门控）+ D3D12/Vulkan 双后端非绑定面共享纹理助手（`D3D12_HEAP_FLAG_SHARED`/`VK_KHR_external_memory` Win32 句柄，不改 GPUTexture 绑定面）+ CPU 读回→C++→C#→网页 canvas（path=cpu-readback）。**结论：原生渲染进网页用 CPU 读回可行（双后端同源对账证，帧 hash 跨后端一致）；零拷贝互操作当前 WebView2 不可行**（WebGPU 无导入平台句柄入口，GPUWeb #5167），自由 dock 后续走**路线 B 透明叠层或 CPU-GPU 桥**。验收：双后端绿跑 + 各四红态 + 截图视觉（不前置）+ 22 用例零差异 + CoreTests 26 + 绑定基线 0/0/0。新能力规范 `openspec/specs/editor-web-render-spike/spec.md` 生效。**环境修复**：VS 更新致 libclang18 解析不了 MSVC 14.52 STL，升 libclang 21（外部 CACodeGen 仓）+ build.py 工具集 pin VS2022 14.44（14.52 对 string_literal constexpr NTTP 回归 C2975）。

**ImGui 编辑器 GUI 方向（2026-11-29）**：经项目 CodeGen 接 ImGui 做编辑器 GUI（与 WebView2 网页方案并行的原生 ImGui 路线）。绑定首切片 change `imgui-editor-framework`：引擎自有 `imgui_display::IImGui` 正向 `CA_BIND` 窄面（首批 5 方法 Begin/End/Button/Text/Checkbox）+ `ImGuiBinding` 转发 ImGui:: + 经 IScriptHost 实例表登记（编号 14）+ C# 经 get_interface_api 取表画 UI，渲染走 IMGUIContext→renderBackend（零裸 API）；TestImGuiBinding 独立进程可测（输入注入 + 独立 oracle）。**docking 方向（用户 2026-11-29 裁定）**：docking 完全在 C++ 层处理，**不暴露 C# 接口**——C++ IMGUIContext 管 dockspace 布局（已有 `DockSpace`/`DockingEnable`）与窗口到 dock 节点的分配，C# 框架只管窗口内容与生命周期（EditorWindow.OnGUI），`IImGui` 保持窄面不加 DockSpace。后置方向（各自另立 change）：C# EditorWindow/GUI 框架、Image 桥接、InputText、反向帧回调、编辑器宿主接入。

**绑定首切片已落地（2026-11-29）**：change `imgui-editor-framework` 7/7 完成并归档到 `openspec/changes/archive/2026-11-29-imgui-editor-framework/`——`imgui_display::IImGui` 5 方法经 CodeGen 出 `imgui_display__IImGui.Bindings.cpp/.cs`，`ImGuiBinding` 逐方法转发 `ImGui::`，注册三处落地（IMGUIContext 链 `ScriptHost` + CSharpHost `kBindingPolicies` 补行 + `SetInterfaceInstance` 登记，C# 经 `get_interface_api` 取表画 UI），新测试 `TestImGuiBinding` 独立进程可测（输入注入 + 读数文件 + 独立 oracle）。验收：TestImGuiBinding 通过、三红态干净、run-all 两后端 22/22、CoreTests 26、绑定基线 224 对账 0/0/0、2.2 中文截图视觉验收通过。新能力规范 `openspec/specs/editor-imgui-framework/spec.md`（5 要求/8 场景）生效。

**docking + SceneView 已落地（2026-11-29）**：change `imgui-docking-sceneview` 9/9 完成并归档到 `openspec/changes/archive/2026-11-29-imgui-docking-sceneview/`——C++ `DockBuilder` 默认布局（docking 全在 C++、不暴露 C#）、反向帧回调 `IImGuiUI`（门控新帧路径 NewFrame→dockspace→OnFrame→Render→Draw，单一 C# 回调、主线程）、`IImGui.SceneView` 收 C# 外部 `GPUTexture` 并返回 `imgui_display::SceneViewRect`、C# 渲染管线跨图排序（OnFrame 内用 `ScriptRenderTarget` 渲自有 RT，先于 ImGui 采样）、双 SceneView 同 dock 各自独立 RT/相机。验收读数：run-all 两后端各 22/22、CoreTests 26、绑定基线换锚 224→228（5 变/4 增/0 删）、spike 与各定向用例 validation 日志 0 字节、双 SceneView 截图视觉验收（两窗各自当帧色）。新能力规范 `openspec/specs/editor-imgui-docking-sceneview/spec.md`（6 要求/10 场景）生效，`editor-imgui-framework` 规范 MODIFIED（IImGui 五→六方法、审计 121）。

**ImGui 内嵌网页 spike 已落地（2026-11-30）**：change `imgui-webview-spike` 6/6 完成并归档到 `openspec/changes/archive/2026-11-30-imgui-webview-spike/`——**ImGui 窗内嵌 WebView2 网页**的两条硬通路各自钉死：① 像素通路＝窗口模式 WebView2 离屏宿主（子 HWND 用 `SetWindowPos` 摆屏外保持 visible，UDF 用 spike 专用 `%TEMP%\cascaded-imgui-webview-spike`）→ `CapturePreviewAsync` 取 PNG → 纯 C# PNG 解码 → `CreateGPUTexture`(RGBA8 480x320) 上传 → `IImGui.SceneView` 外部纹理路径画进 ImGui 窗（复用 docking 批的 `m_ExternalTexture` 路径，零新绑定、零 C++ 产品代码改动）；② 输入通路＝**CDP `Input.dispatchMouseEvent`** 转发（ImGui 窗悬停时按 `io.MousePos`−内容区原点换算 CSS 坐标，鼠标移动/左键按下释放/滚轮），`ExecuteScriptAsync` 读页面按钮矩形与点击计数当独立 oracle。原设计的 composition 控制器 + 读回宿主 D3D11 交换链路线**已证伪并留记录**：`WebView2.h`（NuGet 1.0.4370.26）中 `SwapChain`/`IDXGI`/`D3D11` 零命中、官方 WinComp 示例无交换链无读回、[WebView2Feedback#20](https://github.com/MicrosoftEdge/WebView2Feedback/issues/20) 要 DXGI surface 至今 open；`PostMessage` 合成鼠标消息同样被实测证伪（坐标命中、转发计数正常、页面点击计数仍 0，Chromium 不读队列消息），故输入改走 CDP。验收读数：双后端（Vulkan/D3D12）绿跑且写死像素色一致、三种红态互异（①门控不建 WebView2＝窗背景 (17,17,17,240)、②不转发＝点击计数 0 且按钮仍红、③显式白底负控页证明像素来自网页）加运行时缺失显式报错、run-all 两后端各 22/22（终态复跑同读数）、CoreTests 26、交互模式点击前后对照截图（前蓝底红按钮/后按钮变绿，PrintWindow 不置前）。新能力规范 `openspec/specs/imgui-webview-panel/spec.md`（4 要求/10 场景）生效。后置：资产浏览器移植、GraphicsCapture 实时帧（CapturePreview 异步往返仅够面板级刷新）、键盘/IME/光标、resize 跟随、C# API 面。

**资产浏览器移植已落地（2026-11-30）**：change `imgui-asset-browser` 7/7 完成并归档到 `openspec/changes/archive/2026-11-30-imgui-asset-browser/`——把现有 `EditorWeb/assets.html` 用 spike 宿主栈嵌进 ImGui 编辑器 dock 窗，**前端 assets.html/assets.ts、协议 v1、数据路径零改动、零新绑定**。产物五件：① **EditorService 仅后端模式**（门控 `CASCADED_EDITOR_SHELL`，默认 on）——off 跳过 WebView2 壳窗与控制器，HTTP/WS 监听、`list-assets`/`assets-changed` 协议与源显示注册照常，并有 state=running + shell=off 正就绪读数（不依赖窗非空），默认 on 零回归；② **通用 `WebViewPanelHost`**（传输层：屏外子窗/CapturePreview 桥/CDP 输入/导航 4xx/5xx 一律失败；每面板配置：URL/尺寸/UDF/门控前缀/握手脚本/oracle 解析/读数 writer），`WebViewPanelProbe` 改用之且 spike 稳定键集零回归；③ **资产浏览器 ImGui 窗** `SceneView("资产浏览器", id, tex)` 单调用、经 C++ DockBuilder 名单登记进 **dock 底部独立节点**（不与 Console 同页签），CJK 字形按整词补 5 码点让页签标题「资产浏览器」五字齐全；④ **可点资产树全转发链**（oracle 元素矩形 → ImGui 内容区坐标 → io 鼠标注入 → 探针 CDP 转发，不直发 CDP）——真实页面只有折叠/刷新/滚动，无文件选中；⑤ **临时根零污染**——显示判据只读真实 `CAResources`，写/删判据只在 `%TEMP%` fixture 根（镜像结构、写后 remove_all，`git status -- CAResources` 空）。验收读数：**绿态六条**（仅后端模式、仅后端供数、尺寸收敛、真实资产树 30 条、折叠 open 1→0 且可见 30→6、临时根刷新 3→4→3）、**四红态 + 两门控红态**（红①无服务报命名错误码、红①附 503 判导航失败、红②不转发 open 不变、红③白底页像素白且读不到目录名；门控 ignore-off 点名 `E_ASSETBROWSER_SHELL_WINDOW`、stay-starting 点名 `E_ASSETBROWSER_EDITOR_READY`）、run-all 两后端各 22/22（终态复跑同读数）、CoreTests 26、**4.2 截图视觉**（PrintWindow 不置前：Game→GameEntry.cs、Images 三文件、Models→VikingRoom.fbx、Shaders 折叠态、source-omitted 行、页头「资产浏览器 已连接 刷新资产 共 30 条」逐项可读，`openspec/changes/archive/2026-11-30-imgui-asset-browser/evidence/4.2-shot.png`）。新能力规范 `openspec/specs/imgui-asset-browser/spec.md`（4 要求/8 场景）生效；`editor-window-panel` 规范 MODIFIED（壳创建挂 `CASCADED_EDITOR_SHELL=on` 条件、off 为仅后端模式且有正就绪读数，「仅后端模式（SHELL=off）供数且无壳」场景已进主规范）。

**ImGui 编辑器壳已落地（2026-12-04）**：change `editor-imgui-shell` 8/8 完成并归档到 `openspec/changes/archive/2026-12-04-editor-imgui-shell/`——`CASCADED_EDITOR_UI=imgui` 时把 ImGui 帧宿主接进编辑器路径（C++ 每帧驱动门控 docking 帧循环，`SetFrameCallback` 回调 C# `ImGuiEditorShell`），壳内 SceneView（外部纹理跨图、绿底红三角）、资产浏览器、Hierarchy/Console 四窗与 dock 主机真实出现；面板捕获默认 30 帧（`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 可配）且输入后补捕，消息泵判据用 `IsHungAppWindow`；真实鼠标可点资产树，资产浏览器可拖出成平台视口。webview（默认）零回归；UI=imgui 时 EditorService 走仅后端（SHELL=off）供数。验收：两后端 run-all 零差异 + CoreTests + `TestEditorImGuiShell` 注册四处 + 截图视觉（绿底红三角与真实资产树）。新能力规范 `openspec/specs/editor-imgui-shell/spec.md`（4 要求/10 场景）生效，`editor-window-panel` 的 Scene view 要求按 webview/imgui 双路径 MODIFIED。

**CEF 实时网页面板已落地（2026-12-04）**：change `cef-realtime-web-panel` 14/14 完成并归档到 `openspec/changes/archive/2026-12-04-cef-realtime-web-panel/`——新增 `CefWebView/` 模块（CEF 158.0.6，`CefExecuteProcess` 分派、`CefDoMessageLoopWork` 并入主循环、适配器钉死、`bin/cef/` 隔离落位防 DLL 劫持），加速离屏帧经 D3D12 直开/Vulkan pooled 导入进后端纹理；`ImGuiEditorShell` 资产浏览器面板从 WebView2 `CapturePreview` 快照换成 `CefPanelHost` 实时帧，鼠标走 CEF 原生 `SendMouse*`、DOM oracle 走新写迷你 CDP 客户端，CEF 视图尺寸跟随面板内容区；`CASCADED_EDITOR_PANEL_CAPTURE_INTERVAL` 随快照链退役删除。验收：两后端 120 帧条纹前进、输入帧差 ≤2、回调内 p95 ≤16.667ms、run-all/CoreTests 零回归 + 三张截图视觉（实时帧、浮窗、门控错误态）。新能力规范 `openspec/specs/cef-webview/spec.md`（5 要求/10 场景）生效，`imgui-asset-browser` 的资产树要求 MODIFIED（CEF 实时帧 + 原生输入 + CDP oracle）。

**CEF 加速离屏 spike 已随档（2026-12-04）**：change `cef-accelerated-osr-spike` 10/10 完成并归档到 `openspec/changes/archive/2026-12-04-cef-accelerated-osr-spike/`——它是产品化 change `cef-realtime-web-panel` 的前置可行性验证（独立探针 `Test/CefOsrSpike/`，根 `CMakeLists.txt` 用 `option(CEF_OSR_SPIKE ... OFF)` 门控、默认不进构建、不改产品代码路径）：D3D12 直开 `OpenSharedHandle` 与 Vulkan `D3D11_TEXTURE` 导入两条每帧拷贝通路真机跑通（各 120 回调、5 采样点 0 不符；回调内 p95 ≤1.682ms，帧率锚预算 16.667ms），两侧适配器 LUID 相等，生命周期 20 次创建销毁 + 3 次杀渲染进程 + 1 次页面崩溃后无净增长（1687 ≤ 基线 1816 句柄），前端回归零差异，`out/cef-spike/` 隔离落位七项 Test-Path 全过；结论「通过」与全部读数在 `openspec/changes/archive/2026-12-04-cef-accelerated-osr-spike/evidence/7.1-结论.md`。新能力规范 `openspec/specs/cef-osr-spike/spec.md`（6 要求/14 场景）生效。

**ImGui 原生停靠拖回已落地（2026-12-04）**：change `dock-drop-retarget` 7/7 完成并归档到 `openspec/changes/archive/2026-12-04-dock-drop-retarget/`——资产浏览器从平台视口拖回主窗改由 ImGui 原生停靠机制完成（松手帧入队、下一帧 NewFrame 并入），删掉两代引擎侧兜底（兜底吞落点意图、与原生请求竞态崩溃的记录见 `docs/failed-approaches.md`）；上游「拖放目标切换帧松手不交付」如实接受并文档化。壳读数新增 `shell_dock_node_asset`/`shell_dock_node_console`/`cef_tab_visible`/`cef_input_gate_selftest` 四键，并入后不可见页签不转发输入且 CEF 帧泵不停。验收：`TestDockDropRetarget` 时序回归（当帧不并入、下一帧并入，红态门控可失败）+ 两后端交互验收与回归。生效规范 `openspec/specs/editor-imgui-docking-sceneview/spec.md` 追加 1 条要求（6→7 条，3 场景）。

**临时根统一已落地（2026-12-04）**：change `temp-dirs-to-workspace` 10/10 完成并归档到 `openspec/changes/archive/2026-12-04-temp-dirs-to-workspace/`——C++/C# 两侧的临时目录统一到工作区 `<仓库根>\tmp`（`CASCADED_TMP_DIR` 优先；找不到仓库根显式报错，不静默退回 `%TEMP%`），测试、脚本、`CSharpHost/README.md` 的 `%TEMP%` 引用同批迁移；`imgui-webview-panel` 的宿主要求 MODIFIED（UDF 根改为统一临时根）且 Purpose 段手工同步。

**编辑器 agent 控制面已完成验收（2026-12-05，2026-12-06 归档）**。EditorService 提供状态查询、语义操作和遮挡状态下的截图。三命令已通过双后端验收，可用于后续场景编辑操作的端到端检查。[验收记录](../openspec/changes/archive/2026-12-06-editor-agent-control/evidence/3.5-final-build.txt)

**Unity 风格默认布局已落地（2026-12-05）**：用户裁定「你这个默认布局不是我定的我也不喜欢，给我参考unity做」——默认布局改左 Hierarchy/中 SceneView/右 Inspector/底部资产+Console 同节点页签（默认选中资产页），Inspector 占位窗落地；比例复用既有值不发明新数字。change `editor-unity-layout` 6/6 完成并归档到 `openspec/changes/archive/2026-12-05-editor-unity-layout/`。生效规范 `openspec/specs/editor-imgui-shell/spec.md` MODIFIED 2 条（「编辑器必须有 C++ ImGui 帧宿主驱动门控帧循环」五窗→六窗、「ImGui 壳必须显示场景与资产浏览器且拖出原生窗口」Unity 布局整条替换）。

**资产管理器完善已落地（2026-12-05）**：用户裁定「先完善资产管理器」并勾选三项——文件选中+详情（按需拉取，AssetEntry 维持两字段极简）、搜索/过滤框（纯前端）、shLib 程序集展开（库节点+模块子条目，数据来自既有提取链；slang 反射明确不做留后续）。change `asset-browser-v2` 9/9 完成并归档到 `openspec/changes/archive/2026-12-05-asset-browser-v2/`，即资产浏览器生长路径 v1→v2 的落地批（缩略图为 v3 候选，用户未勾）。生效规范 `openspec/specs/editor-asset-browser/spec.md` MODIFIED 1 条（协议加法必须以 PROTOCOL.md 为唯一事实源：asset-details 命令/八错误码/shader-module 虚拟路径基准/握手 assetV2 字段）+ ADDED 3 条（选中+详情/路径过滤/shader 库模块虚拟子条目），要求数 5→8。

### 阶段 7：独立程序与验证游戏

目标是补齐独立程序入口、资产打包和 C# 运行时部署。先以第三人称 3D 物理沙盒验证模块组合，再按玩法补充动画、音频和运行时界面。根据性能数据决定哪些 C# 热路径需要下沉到 C++。

阶段结果是将编辑器中制作的同一个沙盒场景导出，在没有编辑器和测试宿主的环境启动独立游戏，验证资源、脚本与选用的原生包可用。

### 近期开发顺序

**[全仓专项审计与整改](#全仓专项审计与整改)** RA-01～14 已归档。GM-06C 的单布局结果只作历史样本，通用共页以 RA-02 的验收为准。

**[ECS 材质与渲染管线](#ecs-材质与渲染管线)** MAT-01～05、ASSET-01～04 与场景组件前置 3D-02～04 已完成。Mesh3D 可选入 ECS 材质编辑，保留不依赖 ECS 的入口。[MAT-07A～D](#mat-07-审计后续) 已完成快照关停、上传失败处理、句柄分配与 D3D12 暂存页优化。

**[GPU 资源同步与渲染质量收尾（路线 B 组合一已全部归档）](#gpu-内存统计与优化)** GM-07A/B、GS-01～04、GM-09 与 **GM-10A～F、GM-04、B1、B2 已归档**。组合一 5 项引擎后端与构建基础设施清账已全部按顺序归档：**B3** [`2026-12-27-async-d3d12-readback`](../openspec/changes/archive/2026-12-27-async-d3d12-readback/evidence/verification.md) → **B3b** [`2026-12-27-async-vulkan-readback`](../openspec/changes/archive/2026-12-27-async-vulkan-readback/evidence/verification.md) → **B4** [`2026-12-27-harden-build-and-codegen-hygiene`](../openspec/changes/archive/2026-12-27-harden-build-and-codegen-hygiene/evidence/verification.md) → **B5** [`2026-12-27-verify-imgui-viewport-teardown`](../openspec/changes/archive/2026-12-27-verify-imgui-viewport-teardown/evidence/verification.md) → **B6** [`2026-12-27-guard-legacy-shlib-texture-layouts`](../openspec/changes/archive/2026-12-27-guard-legacy-shlib-texture-layouts/evidence/verification.md)；GM-05（Mesh3D 批量绘制）属于工程/示例端管线优化，不归入引擎图形后端缺陷。GM-06 持久小 Buffer 子分配不依赖 Tight Alignment。

**[复审遗留问题](#复审遗留问题)** ImGui 多视口/初始化失败退出清理（B5）与旧 `shLib-v2` 纹理布局迁移保护（B6）均已归档；针对真实桌面交互与对抗复审暴露的运行时缺陷与验收体系漏洞，两项 P0 顺序专项已全部完成并归档：**ED-01** [`2026-12-27-harden-editor-responsiveness-and-acceptance`](../openspec/changes/archive/2026-12-27-harden-editor-responsiveness-and-acceptance/evidence/verification.md) → **ED-02** [`2026-12-27-rebuild-editor-product-acceptance-and-governance`](../openspec/changes/archive/2026-12-27-rebuild-editor-product-acceptance-and-governance/evidence/verification.md)。

**[3D 游戏与编辑器（视口编辑、物理核心链、项目侧沙盒与独立编辑器入口已全部归档）](#3d-游戏与编辑器)** 路线 B 组合一、视口编辑与空间基础 4 项（`3D-01`、`3D-01b`、`3D-05`、`3D-06`）、物理与角色控制 4 项（`3D-10`～`3D-13`）及交互可视化与独立编辑器闭环 3 项已全部按顺序归档：**3D-07** [`2026-12-27-edit-transforms-with-gizmos`](../openspec/changes/archive/2026-12-27-edit-transforms-with-gizmos/evidence/verification.md) → **3D-14** [`2026-12-27-build-third-person-sandbox`](../openspec/changes/archive/2026-12-27-build-third-person-sandbox/evidence/verification.md) → **3D-15** [`2026-12-27-add-standalone-editor-launcher`](../openspec/changes/archive/2026-12-27-add-standalone-editor-launcher/evidence/verification.md)。**[图形接口与性能](#通用性能插桩)** 已全部交付 P0 至 P5（含内置可装卸 `Profiler_Builtin.dll` 与双后端 GPU 计时关联，2027-01-01 归档）。**[多线程与任务调度](#多线程与任务调度)** 已完成原生调度（T0～T2）、C++/C# 异步接口（T3a～T5）及真实负载验证（T6～T10b）。

### 全仓专项审计与整改

2026-12-25 全仓审计共登记 **25 项**，修复状态见下表。A01～A18 对应原报告编号 01～18，B01～B07 按原报告的其他工程问题顺序编号。条件反例说明触发条件成立时的缺口，待核项保留证据边界。未证实主观操纵，也未发现足以确认跑分作弊的证据。

**六类禁令**按 ①硬编码、②测试过拟合、③应试式开发、④跑分作弊、⑤规格投机、⑥奖励黑客编号。表中只标涉及的嫌疑，每个 change 的设计均逐类审查。A 类发现即暂停相关结论或放行，直到排除嫌疑并复审，或修复、复验和复审通过。B 类单列工程缺陷和契约疑点，不据此推断动机。旧记录原样保留，以下更正立即生效。

**执行优先级**按表内顺序。P0 处理验收基础、用户已拒收的优化及当前正确性，P1 处理绑定、宿主和调试路径，P2 处理独立探针与历史证据。优先级只决定排期，不豁免任何缺陷。RA-08 先于 RA-09～11 的绑定验收。RA-01 已恢复 Python 优化模式的验收检查。无依赖的工作可独立推进。

| 优先级 | Change | 发现 | 先后依据 |
|---|---|---|---|
| P0 | [RA-01 验收脚本在优化模式下仍能拦截错误](../openspec/changes/archive/2026-12-25-guard-python-acceptance-checks/proposal.md) | A13 | 已归档。已替换可删除的断言，五模式矩阵与真实发布、编辑器检查通过。 |
| P0 | [RA-02 重做 GM-06C 的共页分配和独立核账](../openspec/changes/archive/2026-12-25-generalize-d3d12-persistent-buffer-pooling/proposal.md) | A01、A02 | 已归档。兼容步长变长共页及独立核账通过，混用成本见 [GM-09](#d3d12-持久共页后续审计)。 |
| P0 | [RA-03 Vulkan 录制失败传播与状态发布](../openspec/changes/archive/2026-12-25-propagate-vulkan-graph-recording-failures/proposal.md) | B01 | 已归档。Vulkan 必要录制失败中止整图。首段、后段故障零提交，同设备恢复通过。真实部分提交单独保留已接受前缀。 |
| P0 | [RA-04 模块初始化中断后的安全析构](../openspec/changes/archive/2026-12-25-guard-partial-module-teardown/proposal.md) | B02 | 已归档。实际创建的实例按逆注册序释放。登记与链接中断、真实 DLL 卸载和双后端退出均已验证。 |
| P0 | [RA-05 核清并保持批写的可观察顺序](../openspec/changes/archive/2026-12-25-preserve-batched-file-write-order/proposal.md) | B03 | 已归档。同批按接受顺序覆盖，保留失败重试和条件替换。三种运行条件各通过 126 组序列。 |
| P0 | [RA-06 消除 Shader 入口集合的位宽截断](../openspec/changes/archive/2026-12-25-scale-shader-entry-membership/proposal.md) | B04 | 已归档。双端保留跨字入口集合，同步维持保守覆盖。shLib-v4 保留 v3 前缀，旧高入口库须重建。实测 67 和 99 入口、双端挂载、换代与缓存。 |
| P0 | [RA-07 统一场景错误语义并核验真实提交](../openspec/changes/archive/2026-12-25-verify-scene-failure-submissions/proposal.md) | A06、A07 | 已归档。双后端逐帧核对原生图、视口提交结果及恢复像素。坏网格和无有效批次的坏着色器只清屏，局部材质错误保留有效批次。显式输出在首次尝试后禁止重放。 |
| P1 | [RA-08 用完整身份区分夹具、工厂和真实绑定](../openspec/changes/archive/2026-12-26-classify-binding-slots-by-identity/proposal.md) | A04、A05 | 已归档。按完整声明、段、方法签名及实际槽对账。双端反向工厂通过，18+7 个编号和 581 槽保持不变。 |
| P1 | [RA-09 值类工厂与图重放共用显式通道](../openspec/changes/archive/2026-12-26-bind-value-channels-explicitly/proposal.md) | A03 | 已归档。三类值构造显式关联枚举与载荷。调序后两端重放历史帧和新帧，逐项核对纹理与窗口实例。 |
| P1 | [RA-10 隔离窗口自检并统一窗口绑定契约](../openspec/changes/archive/2026-12-26-isolate-window-probes-and-callback-errors/proposal.md) | A17、B05、B06 | 已归档。普通窗口与测试驱动分离。双后端覆盖半绑定、同宿主恢复、两段式索引和带错关停。 |
| P1 | [RA-11 统一反向解析并移出公开测试入口](../openspec/changes/archive/2026-12-26-route-registered-reverse-interfaces/proposal.md) | A18、B07 | 已归档。按登记表与方向类型生成反向路由，移除两个测试虚槽，双端 6 类实际回调与借用、失效、真实取表回归通过。 |
| P1 | [RA-12 让读回故障注入经过真实能力判定](../openspec/changes/archive/2026-12-26-isolate-backbuffer-capability-injection/proposal.md) | A16 | 已归档。仅 Debug 精确 1 替换登记输入。双端真实呈现、同帧离屏读回和拒绝判定已核验。 |
| P2 | [RA-13 校正 CEF 独立探针的样本和帧对应关系](../openspec/changes/archive/2026-12-26-verify-cef-spike-frame-correspondence/proposal.md) | A08、A09 | 已归档。独立发布与本次原纹理、目标三方核对，真实首帧与重送保留，17 组复测。旧逐帧及错号证明已更正。 |
| P2 | [RA-14 逐项更正历史验收结论并保留原件](../openspec/changes/archive/2026-12-26-qualify-historical-acceptance-records/proposal.md) | A10、A11、A12、A14、A15 | 已归档。[五项补审和原件索引](testing.md#historical-acceptance)。三项原证明撤回，两项授权待核。 |

| 编号 | 证据状态 | 涉及禁令 | 发现与影响 | 归属 |
|---|---|---|---|---|
| A01 | 确认，已修复 | ①②⑤ | **GM-06C 只给 80 字节单元素入池**　同用途 64 B × 1、80 B × 2 不入池，视图和账本也写死单元素。 | RA-02 |
| A02 | 确认，已修复 | ①② | **通用 GPU 内存检查器只认 80 字节**　快照把步长、切片和统计桶固定为 80、80、128，无法核验其他合法布局。 | RA-02 |
| A03 | 条件反例，已修复 | ①② | **值类生成依赖构造声明顺序**　ImageHandle 构造声明调序可令工厂与重放交换通道，当前顺序恰好匹配。RA-09 调序改名并移除按序配号，保留历史有效编码。 | RA-09 |
| A04 | 条件反例，已修复 | ①③⑥ | **真实绑定可能被按夹具短名豁免**　真实接口与夹具同短名可漏查，跨段同短名也会被误拒。现核实际来源、完整限定名和登记段，跨段同短名可共存。 | RA-08 |
| A05 | 条件反例，已修复 | ③⑥ | **所有 Create 都被当作合成工厂**　ICefPanel.Create 等普通实例方法的常量返回可能漏检。现单独核实合成构造、真实调用与返回、初始化指针和反向目标。 | RA-08 |
| A06 | 确认，已修复 | ③ | **只有场景测试会把绘制错误重抛给 Tick**　旧探针改变了 Tick 异常，原证据撤回。现有两组入口按相同生产语义报告。 | RA-07 |
| A07 | 确认，已修复 | ③⑥ | **用成功绘制计数证明失败时没有提交**　先提交后失败也能满足成功帧不增，原单一判据撤回。现按次核对原生图与场景、清屏和呈现结果。 | RA-07 |
| A08 | 已修复 | ③⑥ | **CEF 独立探针把首帧任意采样错误排出分母**　首帧一个角错误也可被剔除。耗时仍有记录。独立 READY 与全回调分母。121 次中首角错误检出 1 次。 | RA-13 |
| A09 | 已修复 | ③⑥ | **CEF 探针无法证明每帧都是页面当前帧**　连续重复未达阈值不能证明与页面同帧。暂停采信独立探针逐帧一致结论。独立发布和交付源取证，旧逐帧结论撤回。只证明本次合成帧对应，不证明 JS 最新。 | RA-13 |
| A10 | 原证明撤回 | ⑤⑥ | **Vulkan API 修复把阻塞项勾成完成**　100 帧、窗口、验证层要求未被基线比较证明，撤回全通过结论。[三角形与窗口验证](design.html#history-a10)。 | RA-14 |
| A11 | 原证明撤回 | ⑤⑥ | **Vulkan 崩溃验证被替换为另一后端的单测结果**　VMA 中止仍有记录，D3D12 单测无法证明 Vulkan 多帧稳定，撤回全通过结论。[单项退出与整组退出](design.html#history-a11)。 | RA-14 |
| A12 | 授权待核 | ⑤ | **GPU 查询范围从遮挡和计时缩为计时**　原含遮挡查询，调整授权待核。当前只认可计时范围。[计时、遮挡与管线统计](design.html#history-a12)。 | RA-14 |
| A13 | 条件反例，已修复 | ③⑥ | **部分验收脚本依赖可被关闭的 assert**　Python 优化模式可移除比较和调用，未发现历史启用证据。 | RA-01 |
| A14 | 原证明撤回 | ⑤⑥ | **提前中止帧替代了分配成功**　提前结束帧无法证明命令缓冲分配成功，撤回当次证明，后续成功另计。[提前结束帧与分配成功](design.html#history-a14)。 | RA-14 |
| A15 | 授权待核 | ⑤ | **早期 CodeGen 把真实接线换成合成样本**　9 月以合成样本替代真实接线，范围授权待核。10 月后的真实接线单列。[生成头与真实编译](design.html#history-a15)。 | RA-14 |
| A16 | 已修复 | ③⑥ | **后缓冲读回的模拟拒绝绕过能力判定**　环境变量值为 0 也触发，模拟可绕过真实能力检查。历史依赖待核。旧红态确实依赖模拟，仅支持对拒绝的响应。现经过真实判断，未声称硬件天然不支持。 | RA-12 |
| A17 | 已修复 | ①③ | **普通窗口 Tick 带有固定自检**　普通窗口 Tick 可执行固定无效句柄、越界查询和关窗后建窗。RA-10 自检迁至显式驱动，普通窗口回收后不自动重开。 | RA-10 |
| A18 | 已修复 | ①② | **通用反向解析器只支持一个 CEF 接口**　公开解析拒绝已登记的 IResourceFactory，生成表可解析。测试特判归因待核。已确认原支持范围缺口。现按登记与生成类型分派，6 类实测。 | RA-11 |
| B01 | 本机复现，已修复 | 工程问题 | **Vulkan 同步图可能漏画但报告成功**　帧缓冲创建失败可在其余工作提交后仍发布状态。 | RA-03 |
| B02 | 确认，已修复 | 工程问题 | **模块初始化中断时的析构越界**　未链接时按工厂数索引较短的实例数组。 | RA-04 |
| B03 | 本机复现，已修复 | 工程问题 | **批写覆盖顺序**　旧版重叠写 A、B、XY 产生 AXB，现按顺序写得 AXY。 | RA-05 |
| B04 | 静态反例，已修复 | 工程问题 | **Shader 入口位图位宽**　原版入口 32 起存在越界移位，查询后还强制标记使用。已移除强制全选，双端复核 332 个程序和 20 组反射关系，精确成员与同步覆盖分离。 | RA-06 |
| B05 | 条件反例，已修复 | 工程问题 | **GetMonitor 匹配过宽**　同名其他接口也会被注入 GetMonitorCount。RA-10 索引从参数声明生成，同名与两段式反例均已验证。 | RA-10 |
| B06 | 契约冲突，已修复 | 工程问题 | **回调异常上报契约不一致**　主规范要求下一次主线程调用，GetWindowCount 等路径不转移异常。RA-10 下一次主线程调用先取错，覆盖嵌套、跨表面替换与关停。 | RA-10 |
| B07 | 已修复 | 工程问题 | **公开接口含测试专用入口**　RunTestCode 和 GetInterfaceApiForTest 混入通用公开接口。移除虚槽及覆写，由所有者接入独立验证驱动。 | RA-11 |

### 图形接口已完成的工作

2026-12-13 已完成原生 GPUGraph 录制接口与视口接入。工程通过 CodeGen 生成的 API 组合 Pass、Batch 和 Draw，宿主管理视口借用与呈现。[网页接口方案](design.html#render-api) · [CodeGen 审计](design.html#codegen)

| 顺序 | 变更 | 方向 | 状态 |
| --- | --- | --- | --- |
| A1 | `harden-binding-lifetimes` | 修正链式返回身份与托管上传的存活期 | 已于 2026-12-13 归档 |
| A2 | `refactor-codegen-binding-model` | 用统一的声明与绑定描述驱动两端生成 | 已于 2026-12-13 归档 |
| A3 | `stabilize-binding-method-slots` | 固定重载槽位，加载时核对签名 | 已于 2026-12-13 归档 |
| B | `fix-gpu-graph-recording` | 验证和修复原生计算分派、交错上传 | 已于 2026-12-13 归档 |
| C | `generate-gpu-graph-builders` | 从 C++ 声明生成可组合的 C# 接口，以原生行为和测量结果选型 | 已于 2026-12-13 归档 |
| D | `adopt-generated-viewport-graphs` | 迁移清屏、二维和网格管线，保留旧工程可用性 | 已于 2026-12-13 归档 |

Clear、TwoPass2D 和 Mesh3D 通过 RegisterGraph 录制，宿主只在输出有效时执行一次工程图。Mesh3D 将三次绘制合并到一个光栅 Pass，保留原始索引。旧 Register 工程维持显式提交。

### 渲染性能优化顺序（2026-12-13）

已在原生 RelWithDebInfo 与托管 Release 上完成首轮审计。先测三张按名绑定表，再优化 Draw 数组增长。单批一万次绘制的原生实验中，单独预留数组容量让无顶点绑定和带顶点绑定的录制耗时中位数分别下降约 30% 和 38%。更换绑定容器的收益仍需独立测量。

| 顺序 | 优先级 | OpenSpec 变更 | 目标与先后关系 |
| --- | --- | --- | --- |
| E0 | P0 | `optimize-gpu-graph-binding-containers` | 已归档（2026-12-13）。内联表减少分配但改变公开类型，兼容写入方案收益不稳定。保留原表和分表、全图基准。E0b 已评估只读访问接口，保留直接读取。 |
| E1 | P0 | `reserve-gpu-graph-draws` | 已归档（2026-12-13）。原生可选预留，字段按数量、GPR2 按预扫描有界预留。单批万条的原生、字段和回放中位数下降约 29% 至 37%。 |
| E2 | P0 | `reduce-gpu-graph-copies` | 已归档（2026-12-13）。生成解码器转移独占记录，公开接口保留快照。相对 E1，万条绘制的字段解码中位数再降 48% 至 54%，GPR2 回放再降 41% 至 47%。修复 D3D12 索引缓冲字节偏移。 |
| F | P1 | `reduce-graph-recorder-allocations` | 已归档（2026-12-13）。生成录制器内联短记录、分段保存大批次，保留快照和资源检查。万条共享名称绑定的托管分配下降约 67%，原生提交另由 G 分析。 |
| G | P1 | `profile-gpu-graph-submission` | 已归档（2026-12-13）。完成两后端、三工程、离屏及窗口 CPU 分段测量和像素核验。 |
| G1 | P1 | `reuse-d3d12-frame-resources` | 已归档（2026-12-13）。保留帧槽局部围栏，使用双队列递增值和有界上传页。六组 Tick 中位数下降约 17%–32%，Clear 窗口尾延迟有波动。 |
| G2 | P1 | `batch-vulkan-graphics-submissions` | 已归档（2026-12-13）。纯图形队列按图提交并等待一次。三个窗口样例每帧由 4–6 次降为 2 次，混合队列保留原路径。整帧耗时有升有降。 |
| G3 | P1 | `benchmark-vulkan-submission-pairs` | 已归档（2026-12-13）。同一二进制交错测量，保留原始帧和配对区间。窗口与单批离屏对照均受跨进程波动影响。 |
| G4 | P1 | `trace-vulkan-with-nsight` | 已归档（2026-12-14）。支持 NVTX 阶段、GPU Pass 标记、Systems 时间线与 Graphics 计数器采集。 |
| G5 | P1 | `investigate-vulkan-submission-regression` | 已归档（2026-12-14）。Mesh3D 窗口同进程交错两轮 P50 分别降低 7.62% 和 8.26%，保留合并和帧尾同步。 |
| H0 | P0 | `define-gpu-graph-completion` | 已归档（2026-12-15）。双后端报告实际提交、信号和完成状态，保留默认同步。 |
| H1 | P1 | `measure-vulkan-main-graph-idle` | 已归档（2026-12-15）。单窗口试验中 Mesh3D 整帧 P50 下降 8.27%，普通宿主保留同步。 |
| H2 | P1 | `synchronize-gpu-graphs-by-fence-point` | 已归档（2026-12-15）。双后端已按实际队列完成点推导跨图依赖并延迟回收。 |
| H3 | P1 | `retire-viewport-graphs-on-completion` | 已归档（2026-12-15）。视口按最后读者回收，双帧试验覆盖 72 个进程，保留默认同步。 |
| H4 | P0 | `retire-viewport-submission-experiments` | 已归档（2026-12-15）。已移除在线双槽、等待试验与专用桥，保留安全修复及离线复算。 |
| H5 | P0 | `scope-graph-dependencies-to-resource-uses` | 已归档（2026-12-15）。两后端按实际冲突安排等待，资源完成点与整图回收集合分开维护。 |
| H6 | P1 | `defer-ordinary-gpu-graph-retirement` | 已归档（2026-12-15）。普通 ExecuteGraph 可在 GPU 完成前返回，按图执行保活和回收。显式等待、计时与能力不足时的兼容路径保留。 |

H0 至 H6 已归档。早期条目记录各阶段当时的行为，当前以 H4 至 H6 为准。[原始视口审计](../openspec/changes/archive/2026-12-15-retire-viewport-graphs-on-completion/evidence/viewport-sync-audit.html)保留同步基线。H3 联合试验的 12 组正确性通过，7 组达到性能门槛，结果不能单独归因于纹理轮换。

[H 系列范围审计](graph-sync-audit.html)将范围收敛到 GPUGraph 之间的资源同步。[现行调用规则](design.html#graph-sync)说明了普通 ExecuteGraph 返回后的资源复用和 CPU 读回边界。一次图执行使用一个 FrameContext，后端按实际资源访问和队列完成点安排依赖与回收。工程显式组织资源。视口逻辑帧、隐式多缓冲和呈现节流不属于 H 系列目标。

### GPU 资源同步回归

**GS-01～04 已实现。** 可分别复核跨图依赖、槽退休、故障隔离、图内别名与可重放序列。GM-06 持久共页接入时应复用这些原生记录和边界判据，补充逻辑切片范围与资源状态检查。

| 编号 | 直接前置 | Change | 关键验收 |
| --- | --- | --- | --- |
| GS-01 · P0 | H2、H5、H6、GM-07A/B | [双后端同步回归设施](../openspec/changes/archive/2026-12-22-add-gpu-sync-test-harness/execution.md) | 双端均实测两条队列，D3D12、Vulkan 分别验证 4、2 个在途槽。核对真实提交、屏障、错误副本、门控清理与读回。 |
| GS-02 · P0 | GS-01 | [跨图依赖、回收和故障](../openspec/changes/archive/2026-12-22-test-gpu-graph-queue-dependencies/execution.md) | 36 个独立进程。D3D12 兼容读并行、Vulkan 独占跨族转交与受控同族回落，核对前缀、局部写、双点退休、故障隔离与同址重建。 |
| GS-03 · P0 | GS-02、GM-07A/B | [图内多前驱和多代别名](../openspec/changes/archive/2026-12-22-test-gpu-graph-alias-handoffs/execution.md) | 双端定向图命中双前驱、连续五代、分段重合及三段残留。24 张主图按实际绑定核对全部字，另验有效纹理、拆分和 D3D12 原 16+4 项。 |
| GS-04 · P1 | GS-03 | [生成式测试与失败重放](../openspec/changes/archive/2026-12-22-generate-gpu-sync-replays/execution.md) | 固定四种子、双端 16 例及 16 次原清单重放，逐字和实际提交双判定。保留异同条件、错误副本、工具校准与有界缩减证据。 |

测试复用 GPUBackendTester 和既有后端观察点。实际队列合并、独立队列与受控规划分别报告。同步仍由原有 GPUGraph 执行器、屏障收集与队列提交路径负责，测试设施不接管状态或提交。

**与持久共页的衔接**　GS-03 验证不同原生资源分时使用重叠显存。GM-06B 用 GS 的判据验证多个逻辑句柄共享同一原生 Buffer 的整资源同步，GM-06C 的共页实测仅覆盖固定布局。RA-02 已验证兼容步长共页、同页只读、上传冲突、异页独立、可写对象独占及邻居内容，并复跑 GS 固定回归。后续将持久共页场景加入 GS-04 生成集。

### GPU 内存统计与优化

**GM-01 已完成。** [add-gpu-memory-statistics](../openspec/changes/archive/2026-12-21-add-gpu-memory-statistics/execution.md) 为 Vulkan 和 D3D12 增加按后端实例查询的只读快照及命令行 JSON 导出。分开报告逻辑请求、实际分配、底层块容量、空闲区间、暂存页、待退休资源和系统预算。别名和共享分配只计一次，未知项注明来源和限制，采样不触发设备等待。

GM-01 基线中，同为 80,000 B 的数据，D3D12 一千个 Buffer 分配 65,536,000 B，单个分配 131,072 B，Vulkan 均为 80,000 B。MAT-07D 让每图向同一目标写入一千次 80 B 所需的上传暂存从 32 个常驻页和 968 次临时申请降到 2 页、零临时申请。审计时区分资源对齐、分配器预留、页内空余与外部碎片。不能将保留容量直接判为泄漏，也不能把主机可见的上传内存全部算作独立显存。

紧急修复 **GM-07A → GM-07B**、[GS-01～04 同步回归](#gpu-资源同步回归)、[GM-02A 持久 Buffer 审计](gpu-buffer-memory-audit.html#lifetime)、[GM-08A 视图回收](gpu-buffer-memory-audit.html#views)和 [GM-08B 临时堆留存审计](gpu-buffer-memory-audit.html#transient) 已完成。[GM-02B 图内唯一登记](gpu-buffer-memory-audit.html#vk) 已完成。[GM-02C 放置与回退](gpu-buffer-memory-audit.html#vk-placement) 已完成。[GM-02D 统一规划与屏障对照](gpu-buffer-memory-audit.html#vk-planning) 已完成。[GM-06A 存储拆分](gpu-buffer-memory-audit.html#storage) 已完成。[GM-06B 物理同步](gpu-buffer-memory-audit.html#sync) 已完成。[GM-06C 持久只读共页](gpu-buffer-memory-audit.html#pool) 的通用能力验收曾撤回，[RA-02](#全仓专项审计与整改) 已完成整改与重新验收。[GM-09 持久共页审计](d3d12-buffer-pooling.html) 保留现行策略。下一项为 **GM-05**。前置列只列直接技术依赖，建议顺序见[临时资源分配与回收](#临时资源分配与回收)。

[GM-02 与 GM-06 设计审计](gpu-buffer-memory-audit.html) 已定位 Vulkan 的 6 项重复顶点登记和 4 项外部附件占位。D3D12 采用**方案 A**，每个原生 Buffer 只有一份同步状态。不同切片之间的写冲突按整资源处理，同堆且区间互不重叠的不同原生资源可独立调度。以关闭 Tight Alignment 的独占分配为对照，保留独立逻辑 Buffer 的用法。方案 B 的区间并行优化暂缓。

| 编号 | 前置 | Change 或后续方向 | 判断依据 |
| --- | --- | --- | --- |
| GM-07A · P0 | 现有 D3D12 执行器 | [修复 Buffer 拆分屏障配对](../openspec/changes/archive/2026-12-22-fix-d3d12-split-buffer-barriers/execution.md) | 已验证隔批拆分、相邻完整转换及四种损坏副本，两组均一次 Direct 提交。[审计依据](d3d12-alias-sync-audit.html#split) |
| GM-07B · P0 | GM-07A | [补齐图内临时资源别名交接](../openspec/changes/archive/2026-12-22-synchronize-d3d12-graph-aliases/execution.md) | 已验证双向跨队列、常量、颜色与深度复用及保守回退。正向离屏对照 512 → 320 KiB，增加一次提交和一次等待。[审计反例](d3d12-alias-sync-audit.html#case) |
| GM-02A | GM-01 | [双后端持久 Buffer 生命周期基线](../openspec/changes/archive/2026-12-23-audit-persistent-buffer-lifetimes/execution.md) | 已完成。D3D12 千个 80 B 目标冷建 62.5 MiB，第二轮新旧并存 156.25 MiB，排空后目标归零。Vulkan 两组冷建均为 80,000 B。GM-06C 已覆盖单元素、步长 80 的只读对象参数。保留 Vulkan 别名 15 次绑定、10 项无引用和四张输出对照。 |
| GM-08A · 已完成 | GM-02A、GS-02 | [修复 D3D12 持久 Buffer 视图回收](../openspec/changes/archive/2026-12-23-fix-d3d12-buffer-view-reclamation/execution.md) | 由持久视图缓存归还原集合的公共 CPU 槽。三轮各 1,025 个输入和一个输出，退休后占用从 1,026、2,052、3,078 降为每轮零，保留两页。覆盖在途、失败回滚和跨后端晚释放。 |
| GM-08B · 已完成 | GM-01、GM-07B | [审计 D3D12 图内临时分配的底层留存](../openspec/changes/archive/2026-12-23-audit-d3d12-transient-heap-retention/execution.md) | 真实图每槽大、小、零分别申请 320、128、0 KiB，四槽两轮与尾部轮转共 24 次物理申请、24 次归还。排空后仍持有的别名分配在同槽重置时归还。持续锚定的 8 MiB 主堆复用，32 MiB 上传堆独立列账。未发现错误持有，无产品策略变更。 |
| GM-02B · 已完成 | GM-02A、GS-03 | [Vulkan 图内登记与自然复用](gpu-buffer-memory-audit.html#vk) | 需求查询与正式绑定分别从 15 降至 5，图内少 64 B。五代自然复用通过，队列等待 1 → 16，全局内存屏障条目 30 → 219，后续见 GM-02D。 |
| GM-02C · 已完成 | GM-02B | [Vulkan 放置安全与回退审计](gpu-buffer-memory-audit.html#vk-placement) | 6 种首图路径与同实例恢复、42 个值用例。主路径 49,216 B，受控回退 115,712 B，当时全独立仍有 50,176 B 空池。 |
| GM-02D · 已完成 | GM-02C | [统一 Vulkan 临时资源分配规划](gpu-buffer-memory-audit.html#vk-planning) | 主路旧规划 2 → 0，正常图 49,216 B 不变，受控回退与全独立各 65,600 B。五代自然复用全局屏障条目 219 → 46，收集器调用和等待不变。首图中位耗时上升，次图下降，首图申请波动待观察。 |
| GM-06A · 已完成 | GM-02A | [分离 D3D12 逻辑 Buffer 与物理存储](gpu-buffer-memory-audit.html#storage) | 保持一对一映射。物理存储持有原生资源、末态与访问历史，逻辑对象保留范围和视图。统一校验上传、绑定、读回和生命周期。 |
| GM-06B · 已完成 | GM-06A、GM-07B | [按物理 Buffer 统一 GPUGraph 同步](gpu-buffer-memory-audit.html#sync) | 执行器逐次复核 Draw 和 Dispatch 的实际绑定，提交前拦截命令内冲突。命令之间按整资源处理连续写、图内及跨图依赖、等待、失败隔离和状态发布。本阶段保留独占对照。 |
| GM-06C · 已由 RA-02 修复 | GM-06B | [D3D12 持久小 StructuredBuffer 子分配](gpu-buffer-memory-audit.html#pool) | RA-02 按用途和对齐兼容性分池，按各自步长和元素数动态分配，保留同次访问兼容和 Shader 可写对象独占。单元素 80 B、用途 34 的千个目标冷建 62.5 MiB → 128 KiB。两页逐段分配，清空后零留存。门控场景多一次跨队列等待。 |
| GM-09 · 已归档 | RA-02 | [D3D12 持久 Buffer 子分配性能审计](d3d12-buffer-pooling.html) | 四组同工作量重放完成。维持现行按兼容类共页，生产优化另案。 |
| GM-10A · 已归档 | GM-07B | [修正 D3D12 图内资源描述与分配诊断](../openspec/changes/archive/2026-12-26-fix-d3d12-graph-resource-descriptions/execution.md) | 纯附件与采样对照、深度、复制、纹理及 Buffer UAV 通过。四阶段注入均零提交且同实例恢复。另验证外部终态拒绝后保留内容。 |
| GM-10B · 已归档 | GM-10A、GM-02D、GM-07B | [双后端图内虚拟块动态扩展](../openspec/changes/archive/2026-12-26-grow-graph-transient-memory-blocks/execution.md) | 九张 2K RGBA32F 并存分配 576 MiB，D3D12 两块、Vulkan 三块。两端单张 6K 连续放置、513 MiB 加 16 字节 Buffer 跨界取样、扩块失败撤销与重试通过。 |
| GM-10C · 已归档 | GM-10B、MAT-07D | [D3D12 图内常量目标与上传共页](../openspec/changes/archive/2026-12-26-pack-d3d12-graph-constants/execution.md) | 64 份 4 B 常量目标从 4 MiB 降至 64 KiB，含普通输入的上传从 4.06 MiB 降至 64 KiB。保留 64 次复制，常量转换从 128 次降到 2 次。跨页、超额、故障和双队列回归通过。 |
| GM-10D · 已归档 | GM-10C、GM-06B、RA-02 | [D3D12 通用图内临时 Buffer 子分配](../openspec/changes/archive/2026-12-26-suballocate-d3d12-graph-buffers/execution.md) | 1000 个独立 80、256、1028 B 上传目标分别由 62.5 MiB 降至 128 KiB、256 KiB、1 MiB。混合步长、顶点和索引、双 UAV、双队列与错峰复用通过。间接跨队列冲突由规划反例核验。 |
| GM-04 · 已归档 | GM-02A | [Vulkan 上传页按需增长、对齐与超页上传](../openspec/changes/archive/2026-12-26-adapt-vulkan-upload-staging/execution.md) | 两槽小上传由 128 MiB 降到 128 KiB，突发峰值由 256 MiB 降到 160.125 MiB。超页图像、临时分配失败、跨队列保活与真实交换链读回通过。 |
| GM-10E · 已归档 | GM-10D、GM-04 | [按完成证明回收图内存储并约束缓存预算](../openspec/changes/archive/2026-12-26-retire-graph-memory-by-budget/execution.md) | 按实际队列完成归还。D3D12 四槽相同负载峰值 1280 → 320 KiB，Vulkan 连续突发 160.125 → 80.125 MiB；受控压力每域每提交至多裁一页，回归覆盖真实窗口重建。 |
| GM-10F · 已归档 | GM-10E（含 GM-10A 至 D、GM-04）、GS-04 | [双后端临时资源压力、碎片与同步成本审计](../openspec/changes/archive/2026-12-26-audit-transient-gpu-memory-scaling/execution.md) | [双后端临时资源审计](transient-gpu-memory-audit.html)收录 564 个普通矩阵进程、88 个历史进程、84 个实际寿命进程，完整保留旧拒绝。区分并存与已完成后复用、可写小块与可共页小块及跨队列等待成本。 |
| GM-05 | GM-02A、MAT-07A 和 C 后的绘制复测 | Mesh3D 批量 StructuredBuffer（工程/示例端） | 由项目管线（`Samples/Mesh3D`）选择同类型记录成组、按变化区间上传和实例索引。比较对象数、描述符、复制次数、CPU 耗时与内存节省，保持着色与局部更新正确；属工程端绘制优化而非引擎图形后端缺陷。 |
| GM-03 | GM-02A | D3D12 可选的 Tight Alignment | 按后端实例核对 SDK、D3D12MA、运行时及驱动支持。以关闭时的结果单独衡量开启后的增益，兼容性和基础内存预算均不依赖该能力。 |

#### 临时资源分配与回收

七项均已归档。执行时按 **GM-10A → GM-10B → GM-10C → GM-10D → GM-04 → GM-10E → GM-10F** 推进，随后为 GM-05、GM-03。GM-03 的可选能力不影响这批验收。

**Vulkan 体纹理与子资源视图（B1 已归档 2026-12-26）。** 归档见 [`2026-12-26-fix-vulkan-3d-and-subresource-views`](../openspec/changes/archive/2026-12-26-fix-vulkan-3d-and-subresource-views/evidence/verification.md)。已统一 Vulkan 外部与图内 `e3D` 图像/视图/上传/屏障与 `VK_EXT_image_sliced_view_of_3d` 支持，修复 identity swizzle 丢弃子资源范围、图内纹理忽略 swizzle 与越界视图拒绝。双后端 `TestGraphVolumeViews`（5 份 `.u32` 逐字节全同）与 `TestTextureSubresourceViews` 均通过，Debug 验证层零 VUID。

**公共接口与后端探针封装收敛（B2 已归档 2026-12-26）。** 归档见 [`2026-12-26-isolate-render-interface-probes`](../openspec/changes/archive/2026-12-26-isolate-render-interface-probes/evidence/verification.md)。已将 5 份测试探针头迁入 `Test/RenderProbes/` 并仅在 `CA_SHADER_LIFETIME_PROBES=ON` 时作为私有 include 目录注入，清除 `GraphCacheBudget.h` 故障注入宏与 36 处后端 `Tools/` 相对包含，普通构建双后端 DLL 不再导出 `InstallGraphDependencyProbe`。新增 `Tools/check_interface_encapsulation.py` 自动守卫；双模式（普通与探针构建）回归均通过。

**D3D12 异步回读对齐（B3 已归档 2026-12-27）。** 归档见 [`2026-12-27-async-d3d12-readback`](../openspec/changes/archive/2026-12-27-async-d3d12-readback/evidence/verification.md)。已将 D3D12 外部纹理与非直读外部缓冲 `Readback` 改为真异步提交（复用 `GPUFrameManager::SignalQueue` 队列单调围栏与 GPU 侧 `QueueWait`，移除 `Readback` 内 `WaitIdle` 阻塞，通过 `D3D12AsyncReadbackState` 与 `ComPtr::Reset()` 消除 COM 双重释放并支持后端提前关闭安全排空），补齐 `TestAsyncReadback` 回归并全通普通构建、Debug Layer 与探针构建 `check_d3d12_buffer_pool.py` / `check_gpu_sync.py`。

**Vulkan 异步回读对称对齐（B3b 已归档 2026-12-27）。** 归档见 [`2026-12-27-async-vulkan-readback`](../openspec/changes/archive/2026-12-27-async-vulkan-readback/evidence/verification.md)。已移除 Vulkan `Readback` 入口 `PrepareImmediateAccess` 与末尾 `token->Wait()` 阻塞，以 `VulkanAsyncReadbackState` 复用 `SubmitGraphBatch`/`WaitGraphPoints`（并保留 `!HasGraphTimeline()` 围栏回退、主机缓存失效 `vmaInvalidateAllocation`、命令池互斥释放与关闭期 `DrainInFlightReadbacksLocked`），双后端异步读回回归、Debug 验证层与探针构建 `check_gpu_sync.py` / `check_gpu_queue_dependencies.py` 全通。

**构建链与 CodeGen 工具清账（B4 已归档 2026-12-27）。** 归档见 [`2026-12-27-harden-build-and-codegen-hygiene`](../openspec/changes/archive/2026-12-27-harden-build-and-codegen-hygiene/evidence/verification.md)。已实现 `build.py` 的 `prune_orphan_binding_files` 孤儿绑定清理（命中缓存与全量发布双路径覆盖）、`codegen()` 全量预置占位与同批生成头退出码 6 确定性补跑，以及 `Tools/CodeGen/check_hash_sources.py` 通用规则修复（0 误报，退出码 0）与 `--self-test` 负控自检。

**ImGui 退出多视口与初始化失败专项回归（B5 已归档 2026-12-27）。** 归档见 [`2026-12-27-verify-imgui-viewport-teardown`](../openspec/changes/archive/2026-12-27-verify-imgui-viewport-teardown/evidence/verification.md)。已补齐 `IMGUIContext` 指针空保护、初始化前置校验与失败回滚、`RenderBackend_D3D12::WaitIdle()` 已关闭窗口上下文回收与只读 `IsViewportPoolEmpty()` 查询，双后端 Debug / RelWithDebInfo 通过 `TestImGuiTeardown`（4 条退出路径）、`TestImGuiBinding`、`TestImGuiDockingSceneView` 与 `TestImGuiMultiViewport`。

**旧 `shLib-v2` 纹理布局迁移保护（B6 已归档 2026-12-27）。** 归档见 [`2026-12-27-guard-legacy-shlib-texture-layouts`](../openspec/changes/archive/2026-12-27-guard-legacy-shlib-texture-layouts/evidence/verification.md)。在 `ShaderLibraryGeneration` 与 `IShaderLibraryMounts` 中记录并查询清单格式版本（`shLib-v1`～`shLib-v4`），对缺少 `target_layout` 的 `shLib-v1`/`shLib-v2` 旧库强类型绑定与 `RequireTargetLayout` 给出点名库名、块/模块、旧版本与重导指引的明确拒绝诊断并保留按名查询兼容；顺带修复 D3D12 `eDepthStencil` 资源标志缺失与 Vulkan 模板附着 `stencilLoadOp`/`stencilStoreOp` 丢弃问题，双后端 Debug / RelWithDebInfo 通过 `TestLegacyShLibCompat`、`TestShaderLibraryMounts`、`TestShaderVersions` 与 `check_shader_cache_integration.py`。

3924541b 的本机审计包含 44 个进程，29 个完成，15 个在提交前失败。以下数值仅作为回归输入和对照，不能成为生产准入条件。

- **大纹理。** 纯颜色附件在 D3D12 上出现无效标志组合。加后续采样的对照中，九张 2K RGBA32F 并存可执行，单张同总量 6K 失败。Vulkan 第五张 2K 在虚拟分配阶段失败。两端分别验证纯附件与采样、单体与多块、并存与错峰。
- **小 Buffer。** 千个同时上传的 80 B 临时目标在 D3D12 上占 62.5 MiB，单个等量目标占 128 KiB。Vulkan 两组均为 80,000 B。另有 64 个输入各带一个常量的计算组，D3D12 图内目标共 8 MiB，上传另占约 4.06 MiB。
- **跨图留存。** 逐图等完成的轮转中，D3D12 四槽合计持有 250 MiB 图内目标，换槽重置后可归还。Vulkan 在后续提交维护中释放已完成的执行器及其图内分配，两个上传页另保留 128 MiB。不得从槽历史或主机可见分配推算显存驻留。

全程沿用原 GPUGraph 屏障收集、批次、队列信号和退休机制。物理分配器只提供区间和所有权信息。每项分别保留实施前设计与验收前实现的面向测试用例编程专项审查，不得用整批复审替代。

#### D3D12 持久共页后续审计

[RA-02](../openspec/changes/archive/2026-12-25-generalize-d3d12-persistent-buffer-pooling/design.md) 已按有效对齐的奇数因子划分页类，兼容的不同步长共享物理 Buffer。初始页容量 64 KiB，页内使用 D3D12MA VirtualBlock 默认 TLSF，暂不按固定尺寸分级。原 GM-09A～C 合并为 [GM-09](d3d12-buffer-pooling.html) 并加入综合负载。117 次探针重放、5 次普通重放及 4 次换名乱序补测使用同一设备。以下为四组实验的对照口径。

| 实验组 | 审计问题 | 对照方法与决策依据 |
| --- | --- | --- |
| A | 不同更新频率对象混合产生的额外同步 | 比较频繁上传和很少更新的对象同页与异页。保持逻辑读写、提交顺序和队列映射一致，关联实际物理页、传输写、读取、屏障、跨队列等待及耗时。区分必要依赖和仅因共页增加的等待，评估按更新频率隔离是否值得。 |
| B | 不同生命周期对象混合产生的碎片 | 重放同一创建、释放与完成序列，对照长短寿命对象混放和分开放置。区分在途滞留与可复用空闲，检查长寿命切片占住的稀疏页、最大连续空闲段、峰值及整页回收时点，评估按寿命隔离的收益。 |
| C | 不同尺寸对象混合产生的碎片 | 在同一兼容类内保持请求序列、寿命和更新模式一致，对照变长混放和候选尺寸分级。分别统计对齐填充、页尾、外部碎片、总空闲足够却需增页的次数、实际分配峰值和 CPU 成本，决定是否分级或调整页容量。 |
| D | 综合负载下的收益与代价 | 交叉混合冷热、长短寿命和大小对象，重放同一突发与回填序列。比较独占、现行共页和三种单项分组的同步、碎片、峰值与 CPU 成本，保留与单因素实验相反的结果。 |

本机合成负载下，冷热分离使 20 个门控异对象窗口的额外依赖从 20 次降到 0，综合组原生等待仍为 82 次。寿命隔离将受控收集后的长驻页从 10 降至 2，含首次建批的累计增页从 31 升至 191。按尺寸分级使固定步长峰值从 50 增至 58 页，混合步长从 52 增至 61 页。

继续按兼容类共页，维持 64 KiB 和最后一个租约归还时移除空页。若实景出现持续跨队列冲突或明显低水位留存，再按对应负载评估局部隔离与回填成本。未测试其他页容量、延迟回收或组合预测器。

#### D3D12 内存管理缺口

超大图内资源与常量共页已分别纳入 GM-10B、GM-10C，临时缓存预算见 GM-10E。以下保留未覆盖的独立方向。

| 优先级 | 问题 | 处理方向与证据 |
| --- | --- | --- |
| P1 | 常量读取方式 | GM-10C 完成后结合映射、复制和屏障成本，比较聚合目标与直接读取上传内存的适用范围。 |
| P1 | 纹理上传 | 评估按复制布局共享暂存页，保留行距、子资源偏移及超大请求处理，验证混合上传内容。 |
| P1 | 同步读回 | **B3 与 B3b 均已归档 2026-12-27**（[`2026-12-27-async-d3d12-readback`](../openspec/changes/archive/2026-12-27-async-d3d12-readback/evidence/verification.md)、[`2026-12-27-async-vulkan-readback`](../openspec/changes/archive/2026-12-27-async-vulkan-readback/evidence/verification.md)）：D3D12 与 Vulkan 外部图像与非直读缓冲均已改为基于队列围栏/时间线信号量的对称真异步回读，保留直读与呈现前读回路径。 |
| P2 | 显存预算 | 在 GM-01 分域统计及 GM-10E 临时缓存治理之外，评估持久资源与底层堆的预算响应、空池释放及失败恢复。 |
| P3 | 碎片整理 | 先以同域实际分配失败或扩块证据确认碎片影响，再评估 D3D12MA 搬迁、描述符更新与在途版本安全。 |

### 通用性能插桩

**目标是让同一份 C++ 和 C# 插桩能在不同后端上使用。** 宿主在启动时选用一个采集后端，也可以不加载。业务模块不依赖分析器、编辑器或图形设备。P0–P5 已全部交付归档（含独立可装卸 `Profiler_Builtin.dll` 与双后端 GPU 计时关联）。

| 顺序 | 优先级 | OpenSpec change | 状态与交付目标 |
|---|---|---|---|
| P0 | 高 | `audit-legacy-timer-overhead` | 已归档（2026-12-16）。[旧计时器审计](../openspec/changes/archive/2026-12-16-audit-legacy-timer-overhead/evidence/audit.html)复现工作线程事件积累，建立可离线复算的开销基线。 |
| P1 | 高 | `add-modular-profiler-runtime` | 已归档（2026-12-16）。通用原生插桩、可选后端、跨 DLL 嵌套与停采排空已验证。 |
| P2 | 高 | `integrate-tracy-profiler` | 已归档（2026-12-16）。可选 Tracy 0.12.2 接管任务及双后端 CPU 区间。旧 Timer 已移除，原提交诊断与 NVTX 仍可独立使用。 |
| P3 | 高 | `generate-managed-profiler-bindings` | 已归档（2026-12-16）。通过 CodeGen 接入 C#，验证停采零跨界、热路径零托管分配、跨语言异常与脚本重载。 |
| P3a | 高 | `add-tracy-profile-cli` | 已归档。通过命令行录制 Vulkan 和 D3D12 空场景，离线统计 CPU 帧间隔、定位长帧、对比两份轨迹。支持 JSON 和可选的 P95 预算，详见[网页手册](design.html#profiler-cli)。 |
| P4 | 高 | `add-builtin-profiler-capture` | 已归档（2027-01-01，见 [`verification.md`](../openspec/changes/archive/2027-01-01-add-builtin-profiler-capture/evidence/verification.md)）。独立可装卸 `Profiler_Builtin.dll`、`CAPF` v1.0 离线 CLI/HTML、`CascadedPlayer --profile-out` 与编辑器可选 `IProfilerControl` 薄入口全部交付并通过双门禁与双复审。 |
| P5 | 高 | `correlate-gpu-graph-timings` | 已归档（2027-01-01，见 [`verification.md`](../openspec/changes/archive/2027-01-01-correlate-gpu-graph-timings/evidence/verification.md)）。双后端可选时钟校准（D3D12 + Vulkan `VK_KHR_calibrated_timestamps`）、宿主门控 `CAPF` v1.1 执行级 GPU 计时关联与诚实多时间域展示全部交付，普通 `ExecuteGraph` 保持零开销。 |

P0 至 P3 已交付。P2、P3 和 P4 都以 P1 为基础，托管工程和内置采集不要求安装 Tracy。P5 扩展 P4 的报告，普通 ExecuteGraph 保持 H6 的回收策略，不增加 GPU 计时查询或等待。帧标记只用于分析分组。

P3 后续修复 `fix-tracy-source-query-shutdown` 已归档（2026-12-16）。录制热重载脚本时，源文件更新或缺失不再阻塞退出。

### 多线程与任务调度

ThreadManager 统一管理 CPU 线程预算和执行队列。模块描述工作、依赖和数据访问权限，有线程亲和性要求的操作才指定执行位置。主线程也能参与通用任务，不预设固定的逻辑、渲染或物理线程。GPU 资源依赖与完成点仍由 GPUGraph 和后端管理。

#### 第一批 · 原生调度器（已完成，2026-12-16）

| 顺序 | OpenSpec change | 交付目标 |
| --- | --- | --- |
| T0 | `audit-thread-manager-performance` | 已归档（2026-12-16）。[调度基准与复跑说明](../openspec/changes/archive/2026-12-16-audit-thread-manager-performance/evidence/report.html) 覆盖 90 个进程。优先验证原生并行迭代分块，其次排查小批提交与队列通知。 |
| T1 | `harden-thread-manager-lifecycle` | 已归档（2026-12-16）。后台预算、队列校验、主线程推进、失败与取消传播、关停排空已接入。编辑器热重载和双后端脚本任务已验证。 |
| T2 | `optimize-thread-manager-scheduling` | 已归档（2026-12-16）。[线程管理与使用示例](design.html#thread-management) 覆盖就绪后串行和按容量动态领块。[T1 与 T2 配对对照](../openspec/changes/archive/2026-12-16-optimize-thread-manager-scheduling/evidence/report.html) 记录采用与撤回的策略。 |

第一批保留现有 TaskGraph 和 C# 公开接口。以四后台、1,024 个独立轻计算索引为例，两次五对复测中 ParallelFor 的配对耗时中位数分别下降 95.9% 和 96.6%。整图、单节点、唤醒和托管投递已在 T8 系列对照。T8b 优化显式提交，托管粒度仍由负载决定。保留共享队列与合格成员唤醒机制，暂缓工作窃取。

#### 第二批 · C++ 与 C# 异步接口（已完成，2026-12-17）

已交付 T3a 至 T4b。T3a 是 T3b 和 T4a 共用的原生投递能力。T4b 依赖 T4a，C# 端无需启用 stdexec。继续复用 ThreadManager 的预算、队列和主线程推进机制，跨语言只传递操作标识、执行位置和完成结果。

| 编号 | OpenSpec change | 预计 | 累计截止 | 验收重点 |
| --- | --- | ---: | ---: | --- |
| T3a | `add-native-execution-dispatch` | 35 分钟 | +0:35 | 已归档。主线程、纯后台和具名队列共用 TryPost，已验证拒绝回滚、回调重入及关停排空。 |
| T3b | `integrate-native-execution-schedulers` | 55 分钟 | +1:30 | 已归档。可选 ThreadManager_Execution 已通过调度组合、停止、同步销毁和双路径网格加载对照。 |
| T4a | `add-managed-continuation-dispatch` | 45 分钟 | +2:15 | 已归档。V3 桥接覆盖主线程推进、后台与串行投递，已验证停帧排空和旧程序集释放。 |
| T4b | `add-managed-execution-awaiters` | 45 分钟 | +3:00 | 已归档。scene.Tasks 已支持三种显式切换，真实玩法与渲染脚本通过双后端像素和关停校验。 |
| T5 | `evaluate-managed-execution-composition` | 30 分钟 | +3:30 | 已归档。沿用 Task.WhenAll。测试原型每批多分配 144 B，耗时差异不确定。[离线报告](../openspec/changes/archive/2026-12-17-evaluate-managed-execution-composition/evidence/report.html) |

T5 沿用异步工厂与 Task.WhenAll。仅在出现无法表达的具体用例且原型通过寿命和成本对照后，才另行考虑公开组合类型。保留对零后台拒绝、关停时主线程推进、旧程序集释放、小批投递波动及 T1 单后台整图成本的回归检查。

#### 第三批 · 真实工作负载验证（已完成，2026-12-17）

T6a、T6b、T6c 均依赖 T3b 和 T4b，彼此可以独立验证，T5 的结论不阻塞它们。按可比工作量对照串行、TaskGraph、ParallelFor、C++ execution 和 C# 异步接口，区分计算、传输、汇合及提交成本。正式迁移 ECS、资源系统或渲染后端另行立项。

| 编号 | OpenSpec change | 预计 | 累计截止 | 验收重点 |
| --- | --- | ---: | ---: | --- |
| T6a | `validate-ecs-execution-workloads` | 40 分钟 | +4:10 | 已归档。100 次失效均零写入。约 1.6 万行的偏斜计算在原生数组上受益，托管整体无稳定改善，保留批量串行。[离线报告](../openspec/changes/archive/2026-12-17-validate-ecs-execution-workloads/evidence/report.html) |
| T6b | `validate-resource-execution-workloads` | 40 分钟 | +4:50 | 已归档。三种资源联合加载通过顺序、失败和双消费者检查。四后台未见稳定收益，单后台托管切换慢约 12%。[离线报告](../openspec/changes/archive/2026-12-17-validate-resource-execution-workloads/evidence/report.html) |
| T6c | `validate-gpugraph-execution-workloads` | 35 分钟 | +5:25 | 已归档。双后端 14,400 批稳定样本读回一致。32 组非空对照的并行准备都更慢，保留轻量绘制的串行准备与单一构图者。[离线报告](../openspec/changes/archive/2026-12-17-validate-gpugraph-execution-workloads/evidence/report.html) |

#### 六小时无人值守执行记录

本批于香港时间 2026-12-17 00:14 开工，预定 06:14 前完成。表中累计截止从开工起算，按表中顺序逐项复核工件、实现、验证、同步规范、归档并单独提交。T5 至 T6c 依次独占采样，共 520 个进程，37,280 批稳定样本。

本轮已在 ECS 玩法、连续帧可见性准备和多纹理加载中复测各条路径，详见下表 T7a 至 T10b。ECS 支持整批校验后写回和指定实体投影。场景剔除和多纹理加载的并行策略仍限测试，保留默认调度方式，不新增固定渲染线程。

### Shader 反射与 C# 参数生成

#### 2026-12-19 · Slang 原生布局与双语言参数模型（S6～S13，含 S8.5，共九项，已完成 S6～S13）

沿用模块管理器与 `CRenderBackend`，不新增公开 Device 或全局当前后端。C++ 与 C# 共享 Shader 逻辑声明。每种语言按实际写入契约生成转换函数，同一契约复用，CPU 表示完全兼容时直接复制。目标缓冲决定写入方式，资源按所属实例、库和代际绑定。不同后端可以同时存在，不强制统一布局，不提高驱动特性要求。

项目启用 Shader CodeGen 后默认只生成 C# 接口和布局写入函数。保留通过项目清单显式生成 C++ 头文件的能力，供未来的项目原生模块使用。项目级 C++ 模块的构建和加载留待后续规划。

起点见[Slang 嵌套布局与绑定审计](slang-layout-audit.html)。升级到 2026.24.2 后，七例中五例通过 Vulkan 静态校验。两例非法产物和引擎中独立的资源下标问题分开处理。按编号推进，每项实施前审查工件，按项目规范在实验前独立审查实际样本和判据。验收后分别同步规范、归档和提交。

| 编号 | OpenSpec change | 依赖 | 交付 |
|---|---|---|---|
| S6 ✅ | `model-slang-target-layouts` | 现有 S1～S5 | 链接反射和 shLib-v3 共享逐位置布局。Vulkan 与 D3D12 完整库和 Mesh3D 均已独立重建，保留 v1 查询和 v2 强类型绘制。 |
| S7 ✅ | `add-layout-aware-shader-objects` | S6 | 参数对象按使用位置和代际寻址。两端验证同名库隔离、子对象重绑、等宽误写保值，以及图内缺失和错误步长零提交。 |
| S8 ✅ | `correct-nested-shader-bindings` | S6、S7 | 两端按实际位置绑定资源与常量。每端 79 个像素和跨队列纹理写后读通过，v3 字节基准保持一致。 |
| S8.5 ✅ | `version-shader-library-mounts` | S7、S8 | 双端同名库按预期版本原子替换，缓存按代隔离。实测旧代管线保活至队列完成，回收后原查询仍可读。 |
| S9 ✅ | `snapshot-graph-shader-parameters` | S7、S8、S8.5 | 原生和 C# 在录制时冻结参数及资源。两端验证重复回放、同名库换代、实际提交前缀保活及未提交尾部回收。 |
| S10 ✅ | `generate-native-and-managed-shader-objects` | S7、S9 | v2 清单默认生成 C#，按需增加 C++。两端验证嵌套参数和快照，原生同进程双实例及独立托管项目通过。 |
| S11 ✅ | `generate-layout-specific-buffer-writers` | S6、S10 | 双语言按目标资源选择批量写入器，核对 160/140 步长、Tree 两种容器、矩阵和失败回滚。DXIL 8 位整数由当前编译器拒绝，仅验 SPIR-V 离线写入。 |
| S12 ✅ | `lower-nested-slang-resource-arrays` | S6、S8、S10 | 保留两层资源索引，规范化 Vulkan 定长资源数组。multi、mixed 两端各验证 88 个新增像素，逐入口拒绝非法字节、绑定及阶段错配。 |
| S13 ✅ | `verify-multi-backend-shader-parameters` | S8.5、S9、S10、S11、S12 | C++ 与 C# 在同一进程按 160/140 步长绘制。换代与释放互相隔离，Mesh3D 迁移后两端图像一致，历史库和异路径项目继续可用。 |

#### S14～S18 · Shader 编译、增量构建与编辑器重载（已完成 S14～S18）

本批按 S14 → S15 → S16 → S17 → S18 顺序推进。S16 完成单次构建内的编译复用，S17 让复用跨越多次构建，S18 以开发者保存文件后在同一编辑器会话看到画面更新为交付目标。

| 编号 | OpenSpec change | 前置 | 交付目标 |
| --- | --- | --- | --- |
| S14 ✅ | [`unify-shader-compile-artifacts`](../openspec/changes/archive/2026-12-20-unify-shader-compile-artifacts/proposal.md) | S13 | 统一一次编译交付的入口字节码、运行时反射和参数布局。编译器归还后仍能使用结果。 |
| S15 ✅ | [`centralize-shader-library-builds`](../openspec/changes/archive/2026-12-20-centralize-shader-library-builds/proposal.md) | S14 | 由 ShaderBuild 统一收集和编译模块，两端各自装配库，保留原命令、库格式和发布校验。 |
| S16 ✅ | [`share-shader-artifacts-with-codegen`](../openspec/changes/archive/2026-12-20-share-shader-artifacts-with-codegen/proposal.md) | S15 | 让项目 CodeGen 和库装配复用同一批结果。Mesh3D 双清单与双库冷构建只需每个目标各编译一次 SceneColor。 |
| S17 ✅ | [`cache-shader-build-dependencies`](../openspec/changes/archive/2026-12-20-cache-shader-build-dependencies/proposal.md) | S16 | 跨进程复用依赖与编译结果。无变化时零次 Slang 编译，改动传递依赖只重编受影响项。 |
| S18 ✅ | [`reload-project-shaders-in-editor`](../openspec/changes/archive/2026-12-20-reload-project-shaders-in-editor/proposal.md) | S17 | 保持编辑器和工程打开，保存后自动编译、反射、生成并重载。按需重编 C#，各参与后端与脚本一致切换，失败保留旧版。 |

**S14～S17 编译与复用验收**

- [x] 联合构建中，同一模块、同一变体在每个目标上只编译一次。C++ / C# CodeGen 读取该次编译的反射数据，资源导入将配套的字节码和反射数据写入 `.shLib`。SPIR-V 与 DXIL 各自保留原生布局。
- [x] 用实际编译次数验证复用效果。源文件、传递依赖、编译选项或 Slang 版本变化时，重新编译受影响的产物，核对生成代码使用的布局与对应库内的布局一致。

**S18 项目 Shader 在编辑器内编译和重载验收**

- [x] 保持同一编辑器进程和工程打开。保存项目 Shader 或其依赖文件后，后台编译受影响的模块，从本次反射结果自动运行 CodeGen，更新工程声明的 C# 和可选 C++ 生成文件。整个流程无需手动运行工具、重新打开工程或重启编辑器。
- [x] 仅修改着色逻辑且生成的 C# 内容不变时，直接重载项目着色器库，保留当前脚本程序集。若生成的 C# 或项目脚本变化，先用候选生成文件编译项目 C#，确保新程序集和各参与后端对应的库能一起生效。生成文件写回不能重复触发编译。可选 C++ 输出只更新头文件。
- [x] 沿用编辑器脚本重载时机。编辑时在安全的更新间隙切换，试玩中可以编译，停止试玩后启用最新版本。连续保存时丢弃过期结果。编译、CodeGen 或加载失败时保留上一个可用版本，Console 显示文件与错误，修正保存后自动重试。
- [x] 用 Mesh3D 在 Vulkan 和 D3D12 分别验证。保持编辑器进程不变，先改颜色观察视口更新，再新增一个参数并从 C# 赋值验证生成和重载，最后引入错误再修复，核对旧画面保留与恢复。

#### S1～S5 历史目标

目标是让工程从 Slang 布局生成 C# 参数和资源绑定，减少手填字节数、矩阵转换和资源名。以 Mesh3D 对照 Vulkan 与 D3D12 实际结果。着色器库和生成器保持独立，旧的按名接口继续可用。

#### 2026-12-17 工作顺序

香港时间 02:01 至 08:01。每项按立项、复核、实现、验证、同步规范、归档、独立提交的顺序推进。未归档项是计划，名称可按复核结果调整。后续优化以正确性与配对证据为前提。

| 编号 | OpenSpec change | 计划截止 | 目标或结论 |
| --- | --- | ---: | --- |
| S1 | `export-slang-parameter-layouts` | 02:36 | 已归档。已链接程序导出两目标字段布局、资源和入口，覆盖实测 160 与 140 字节差异。 |
| S2 | `generate-managed-shader-parameters` | 03:10 | 已归档。生成显式记录、定长数组与必填绑定，.NET 字节读回、遗漏资源与目标漂移测试通过。 |
| S3 | `integrate-mesh3d-shader-parameters` | 03:55 | 已归档。场景上传与绑定改用生成代码，双后端 12 帧哈希一致，18 个编辑器用例通过。 |
| S4 | `guard-shader-layout-compatibility` | 04:25 | 已归档。v2 库校验布局，v1 可按名查询，强类型路径提示重导入。变体实测支持保留各后端槽位解析。 |
| T7a | `audit-ecs-writeback-cost` | 04:40 | 已归档。20 进程 6000 帧。16,384 实体全动时校验 588 μs、写入 327 μs，稀疏组投影 610 μs。 |
| T7b | `optimize-ecs-batch-writeback` | 05:10 | 已归档。异步移动示例按交集比例选择写回方式，两稠密组合计耗时 P50 分别降约 50% 和 46%。 |
| T8 | `audit-task-dispatch-overheads` | 05:45 | 已归档。确认预建任务逐项发布时重复建表，512 项稳定申请约 7.44 MB，后续单独优化。 |
| T9 | `validate-scene-visibility-preparation` | 06:35 | 已归档。两后端 11,520 个计时帧逐帧匹配。32 组总耗时中位数均无确定收益，维持原策略。 |
| T10 | `validate-multi-texture-loading` | 07:05 | 已归档。四后台线程下，2 或 4 张需解码时联合加载 P50 下降约 42% 至 69%。全部驻留时串行更快。 |
| T8b | `optimize-explicit-task-submission` | 07:25 | 已归档。单节点和同序整批不再重建集合。512 项逐个提交总耗时 P50 下降约 93% 至 97%，发布阶段分配中位数为零。 |
| T7c | `evaluate-selective-scene-projection` | 07:45 | 已归档。新增可复用的选择投影。65,536 项选 1/16 时移动加投影 P50 降 96%，每帧重排时降 49%。全量入口保留。 |
| T8c | `audit-managed-task-dispatch` | 08:00 | 已归档。两轮 64,000 批。四后台 64 项轻计算合并为一次投递 P50 降约 92%，重计算需保留并行。 |
| M1 | `decouple-array-ref-from-vulkan` | 05:20 | 已归档。公共头脱离图形宏，独立编译、原生调度及双后端构图回归通过。 |
| T9b | `measure-compact-visibility-results` | 06:10 | 已归档。交付字节在大场景减少 99.5%，总耗时中位数 12/24 组改善，尾部 7/24 组改善。 |
| T10b | `measure-cache-aware-resource-loading` | 06:50 | 已归档。只缺一张时减少后台投递没有确定收益。全命中时合并文件工作使四后台线程三条路径 P95 均回退。 |
| E0b | `audit-graph-binding-read-access` | 07:30 | 已归档。双后端回读通过。4,096 次双流绘制采用只读包装后读取 P50 两轮上升约 25%，维持现有公开表与后端路径。 |
| T8d | `evaluate-managed-map-granularity` | 05:40 | 已归档。两轮 115,200 批。四后台 256 项从 4 切到 32 块，集中重项 P50 下降 64% 至 66%，均匀轻项上升 124% 至 136%，保持默认策略。 |
| S5 | `generate-project-shader-parameters` | 06:25 | 已归档。清单统一生成或只读检查同库多个模块，保护手改文件和失败前快照，Mesh3D 保留原命令，双后端 22 个编辑器场景通过。 |
| R1 | `add-managed-render-gallery` | 07:30 | 已归档。独立 C# 示例含渐变三角形、像素画纹理和双材质。12 组离屏回读与既有视口通过，显式窗口入口尚未人工观察。 |
| R2 | `generate-span-graph-uploads` | 07:46 | 已归档。生成只读跨度三参重载，原生槽位未变。64 次 16 KiB 具名上传的调用线程分配从 1,052,160 B 降至 2,048 B，12 组像素保持一致。 |
| R2b | `verify-viewport-script-activation` | 06:35 | 已归档。复现相同时间戳下重新发布旧脚本的问题，关闭后台编译的增量跳过，保持试玩与回调边界。两端各四次验证实际版本、画面和回滚。 |
| R3a | `audit-managed-handle-encoding` | 07:15 | 已归档。两个后端 180 组样本。复用句柄上传的托管分配与单独 UTF-8 编码一致，外部资源为零。另验收原生名称字节、所有权与回收。 |
| R3b | `bound-managed-handle-encoding` | 07:40 | 已归档。单值类入口的短名称编码上限为 256 B，短名上传的临时数组分配降至零。来自同线程的批次中位耗时降低 0.7%–3.2%，257 B 名称回退 1.3%–1.5%，独立进程耗时不确定。 |
| N1 | `check-roadmap-consistency` | 07:15 | 已归档。只读检查实际路径、阶段二归档日期与名称、阶段三完成比例和近期已归档任务。修复失效引用和维护说明，九组独立测试通过。 |
| I1 | `skip-identical-resource-writes` | 07:52 | 已归档。两端 12 项验收通过。保留序列化回调和失败上报，完全相同的连续内容免写。4 KiB 与 1 MiB 各八次重复保存均未重写，需要读取旧内容。 |
| S4b | `verify-shader-importer-goldens` | 07:30 | 已归档。每端 15 模块各新增 63 个八字节布局标识，按解析位置移除后与旧摘要精确一致。恢复 v2 固定校验，两端真实导入和 14 个反例通过。 |
| Q1 | `escape-gpu-regression-reports` | 07:41 | 已归档。修复报告字符串转义，双端真实失败可读回路径与退出码，空数组、混合记录、截断字符和正常通过均已复验。 |
| I2 | `audit-source-output-retirement` | 07:54 | 已归档。双端均复现旧登记重建文件、覆盖编辑与仅释放登记仍留文件。复核 2 项候选和 8 种保留情况，不启用自动清理。 |
| I3 | `streamline-synchronous-io-batches` | 07:48 | 已归档。同步文件批改由调用线程执行。80 个进程，四后台 4 KiB 单读 P50 两轮下降 45.4% 和 37.9%，完整替换 P95 上升 1.3% 和 5.3%。 |
| I4 | `verify-generated-resource-stream-reads` | 07:51 | 已归档。修正 TResource 读取变长字段时的就绪顺序。单条记录复用文件流，已验证 16,384 个元素、空记录和文件替换，普通批仍延迟填充。 |
| S4c | `verify-shader-mount-version-errors` | 07:53 | 已归档。挂载双端正反顺序 4/4 通过，版本、字段数、目标和摘要独立验收。静默套件另发现网格诊断异常，转 S4d。 |
| S4d | `verify-mesh-shader-failure-routing` | 07:57 | 已归档。08:28 收尾。按帧核对缺参、三项有效绘制和背景像素，双端静默回归 32/32 通过，无窗口或前台激活。 |
| N2 | `reconcile-engine-delivery-records` | 07:59 | 已归档。08:30 收尾。复核 32 项前序规范、双端 32 项静默记录和网页导航，校准旧待办。原计划结束时间 08:01，最后两项逾期。 |

### ECS 材质与渲染管线

**材质类型表达身份，资产保存参数，工程渲染管线决定怎么用。** 例如 `Gold.mat` 和 `Wood.mat` 都可以是 `StandardMaterial`，而 `Grass.mat` 可以是 `FoliageMaterial`。`.mat` 供资产浏览器分类，内部沿用 `type`、`version`、`data` 的 JSON 格式。具体类型由项目声明，文件不绑定 Shader 或 Pass。

场景用 `AssetRef<T>` 保存引用，准备阶段解析目标。运行时直接把 `AssetHandle<T>` 作为 ECS 组件，通过 `Read<Pose, Geometry, AssetHandle<StandardMaterial>>` 筛选，无需再挂身份标记。小参数仍可用独立内联组件，局部差异可用 `Tint`。通用资产生成器负责数据读写和字段描述，Shader CodeGen 负责后端布局。无需材质基类、额外 MaterialId、专用 CodeGen 或 Material Runtime。ECS、资产层和 GPUGraph 不推断渲染策略。

#### 材质第一批已完成

| 编号 | OpenSpec change | 状态 | 已验证行为 |
| --- | --- | --- | --- |
| MAT-01 | [extend-ecs-read-queries](../openspec/changes/archive/2026-12-20-extend-ecs-read-queries/proposal.md) | 已归档 2026-12-20 | World.Read 支持三、四项只读交集。位姿、几何与材质类型为必需项，用 Has 排除隐藏对象，用 TryGet 读取可选覆盖。 |
| MAT-02 | [add-scoped-asset-handles](../openspec/changes/archive/2026-12-20-add-scoped-asset-handles/proposal.md) | 已归档 2026-12-20 | 提供可供 unmanaged 组件共享已登记项目数据的类型化句柄。跨域、同路径替换及脚本换代不会让旧句柄误读新对象。 |
| MAT-03 | [demonstrate-ecs-material-routing](../openspec/changes/archive/2026-12-20-demonstrate-ecs-material-routing/proposal.md) | 已归档 2026-12-20 | RenderGallery 直接查询两种材质句柄，用同一个 Shader 绘制。切换类型、阶段标记、共享参数和局部覆盖，以对象集合和 Vulkan、D3D12 离屏像素分别核对。 |

第一批的 Preview 和 Game 是两种离屏视口入口。MAT-04 将真实编辑文档与独立试玩世界接通。

#### 通用资产编辑与材质接入已完成

| 编号 | OpenSpec change | 状态 | 已验证行为 |
| --- | --- | --- | --- |
| ASSET-01 | [declare-editable-game-assets](../openspec/changes/archive/2026-12-20-declare-editable-game-assets/proposal.md) | 已归档 2026-12-20 | 项目声明后缀、分类和菜单，在资产浏览器右键创建多种 `.mat` 和普通配置，安全写入源与产物。 |
| ASSET-02 | [inspect-game-assets](../openspec/changes/archive/2026-12-20-inspect-game-assets/proposal.md) | 已归档 2026-12-20 | 选中资产后由通用 Inspector 展示颜色、范围、向量和嵌套字段。实时发布有效修改，单独保存、恢复或取消，保护脏文档。 |
| ASSET-03 | [edit-typed-asset-references](../openspec/changes/archive/2026-12-20-edit-typed-asset-references/proposal.md) | 已归档 2026-12-20 | 持久化强类型资产引用，选择、清空或从资产浏览器拖入纹理与材质。校验同后缀不同类型，缺失时保留引用。 |
| ASSET-04 | [manage-asset-edit-history](../openspec/changes/archive/2026-12-20-manage-asset-edit-history/proposal.md) | 已归档 2026-12-20 | 支持撤销、重做、连续拖动合并与保存点。C# 重载保留未保存值，兼容时刷新 Inspector，不兼容时回退。 |
| MAT-04 | [project-scene-into-ecs-views](../openspec/changes/archive/2026-12-20-project-scene-into-ecs-views/proposal.md) | 已归档 2026-12-20 | 按场景 UUID 投影到 Mesh3D 的独立预览数据，试玩使用当前快照，停止后恢复编辑状态。可与资产编辑并行。 |
| MAT-05 | [edit-ecs-material-assets](../openspec/changes/archive/2026-12-20-edit-ecs-material-assets/proposal.md) | 已归档 2026-12-20 | 创建 `Gold.mat`，拖给两个实体，共享修改实时反馈到场景。支持换类、局部覆盖、独立保存重开和试玩隔离。 |

Mesh3D 通过 `MeshEcs=true` 选入材质编辑。Vulkan、D3D12 编辑器均验证了共享改色、切类、局部 Tint、引用失效、试玩隔离、脚本换代和独立保存。示例用 Albedo 和 Tint 的 RGB 着色，纹理和标量可编辑保存。详见[网页手册](design.html#mesh-materials)。

3D-04 负责场景组件操作，ASSET-02 负责资产文档，两者复用字段控件。持久引用在 3D-08 落地前按内容相对键保存，后续接入稳定身份和旧路径迁移。运行期句柄不落盘。

#### MAT-07 审计后续

2026-12-21 已完成 [Mesh3D 上传与绘制审计](mesh3d-material-audit.html)。审计时 H6 已支持普通缓冲跨图同步，Mesh3D 在发生写入时仍显式等待。千对象共享材质、全体移动的离屏诊断中，Vulkan 与 D3D12 的显式等待中位数分别为 1.41 ms 和 0.33 ms，跳过等待未带来稳定的整次 Tick 收益。两端均复现拒绝提交后错误发布缓存。Vulkan 万对象有一轮在关停时崩溃，原因待查。D3D12 万对象超时，该档没有可比较的结果。

MAT-07A、B、C、GM-01 和 MAT-07D 已完成。[GM-02A](gpu-buffer-memory-audit.html#mesh) 已记录持久对象的分配与绑定成本，GM-08A 已修复持久视图回收，GM-08B 已验证图内临时分配的回收与主堆复用。D3D12 GM-06A、B 与 Vulkan GM-02B 至 D 已完成。GM-06C 已由 RA-02 重新验收，临时资源和 Vulkan 上传后续见 [GPU 内存路线](#gpu-内存统计与优化)。

| 顺序 | 优先级 | OpenSpec 变更 | 交付目标 |
| --- | --- | --- | --- |
| MAT-07A | P0 | [guard-recorded-parameter-lifetimes](../openspec/changes/archive/2026-12-21-guard-recorded-parameter-lifetimes/execution.md) | 终结线程只通知会话归还，宿主在有效期内收回租约。双后端核验多父重放、受控关闭、在途保活与压力进程退出。历史异常的唯一触发条件未确定。 |
| MAT-07B | P0 | [report-gpu-graph-submission-outcomes](../openspec/changes/archive/2026-12-21-report-gpu-graph-submission-outcomes/execution.md) | 已接通双端单次执行结果和生成绑定。Mesh3D 上传成功才发布，无额外 WaitIdle。双端验证拒绝重试、改回旧值隔离和真实读回。 |
| MAT-07C | P1 | [reuse-codegen-handle-slots](../openspec/changes/archive/2026-12-21-reuse-codegen-handle-slots/execution.md) | 已统一正反向空闲链，按代际隔离保活。即时错误表只留未清错误。双端千对象同配置对照及独立万句柄探针已完成。 |
| MAT-07D | P1 | [suballocate-d3d12-upload-pages](../openspec/changes/archive/2026-12-21-suballocate-d3d12-upload-pages/execution.md) | 普通缓冲共享槽内页，常量和纹理保持独占。逐字节校验页末、换页和超额分配，分别阻塞两条队列检验在途保活与复用。 |

执行顺序为 A → B → C → GM-01 → D。A 加固关停，B 移除冗余等待，C 延续 A 的归还规则，D 沿用 B 的失败报告。C、D 分别保留优化前后数据。

**绘制性能，建议单独立项**　C 的千对象压测中，Vulkan 后段移动的构批中位数由 147.4 降至 21.3 ms，参数创建仍约 13.7 ms，Rast 录图约 18.5 ms，每帧托管线程分配约 10.3 MB。下一步先拆开测量参数对象创建、批次记录分配与 Rast 重放，验证批量录制是否合算。缓存、合批和实例化由项目管线选择，保留材质与 Shader 解耦，ECS 不承担绘制策略。

#### 后续候选，尚未立项

| 编号 | 方向 | 前置 | 目标 |
| --- | --- | --- | --- |
| MAT-06 | 可选材质预览 | MAT-05 | 工程可提供预览球的绘制逻辑，编辑器管理预览区域。缺少预览实现时仍能完整编辑。 |
| 发布构建 | 资产产物格式评估 | 有发布需求时 | 编辑源保留 JSON，评估发布阶段按目标生成二进制产物的收益和兼容成本。 |

与 [3D 游戏与编辑器](#3d-游戏与编辑器) 共用场景组件和资源身份工作。3D 包不强制依赖 ECS，首批材质验证也不要求先完成物理沙盒。

### 复审遗留问题

2026-12-17 的[交付复审](../openspec/changes/archive/2026-12-17-reconcile-engine-delivery-records/evidence/review.html)留下三个方向。具体复现和验收条件见[待办](backlog.md#review-20261217)。[P3a 命令行工具](#通用性能插桩)已可用于长帧调查。

| 顺序 | 方向 | 交付目标 |
|---|---|---|
| 1 | ImGui 退出清理 | **已归档 2026-12-27（B5）** [`2026-12-27-verify-imgui-viewport-teardown`](../openspec/changes/archive/2026-12-27-verify-imgui-viewport-teardown/evidence/verification.md)：双后端已通过未初始化/重复清理、部分初始化失败回滚、主窗口与独立次级平台视口直接关停及 OS 窗口计数回归。 |
| 2 | 旧 shLib-v2 纹理布局迁移 | **已归档 2026-12-27（B6）** [`2026-12-27-guard-legacy-shlib-texture-layouts`](../openspec/changes/archive/2026-12-27-guard-legacy-shlib-texture-layouts/evidence/verification.md)：挂载元信息已记录清单格式版本（`shLib-v1`～`shLib-v4`），旧库强类型绑定与 `RequireTargetLayout` 点名版本与重导指引并保留按名查询；双后端通过 `float4`/`uint4` 错配拒绝、损坏重载保旧库与升级后真实像素读回回归。 |
| 3 | 编辑器运行时响应与窗口生命周期加固（**ED-01**） | **已归档 2026-12-27** [`2026-12-27-harden-editor-responsiveness-and-acceptance`](../openspec/changes/archive/2026-12-27-harden-editor-responsiveness-and-acceptance/evidence/verification.md)：统一 `CefHost`/`CefPanelHost`/`EditorService` 的 CDP opt-in 门控根除 15 秒卡死、修复 D3D12 关窗 `binary_semaphore` UB 崩溃与 Play 窗缩放/每帧 `WaitIdle()`、修复 `IMGUIContext` `PlatformHandle`/除零保护与 `WindowImpl::GetDpiScale()`、修复 `VulkanWindowHandle` 最小化保护与交互 VSync/最小化节流、消除 `GameScriptCompiler` 启动无故重编并原子校验 `ReloadRelease`、内建 C++/C# 双层慢帧看门狗与全栈热路径日志降噪（Debug Vulkan 每帧日志由 4585.7 B/帧降至 0.6 B/帧，双配置全套回归与 Debug D3D12 试玩窗关闭全绿）。 |
| 4 | 产品级编辑器验收重构与先测后读治理（**ED-02**） | **已归档 2026-12-27** [`2026-12-27-rebuild-editor-product-acceptance-and-governance`](../openspec/changes/archive/2026-12-27-rebuild-editor-product-acceptance-and-governance/evidence/verification.md)：新增通用 `IImGui::LastItemRect()` 与 `ui-query` 只读字段及即时读数刷新；升级 `Tools/check_editor_launcher.py` 纯净环境双后端 `python -O` 35 帧门禁（双配置全绿）与双后端真前台 `SendInput` + GPU 读回 `--interactive` 完整桌面闭环（Vulkan/D3D12 8/8 全过 + 关键态截图目检确认、`ENVIRONMENT_BLOCKED` 退出码 3 实测通过）；并将“先测后读”排障红线与双门禁对抗复审规范写入 `AGENTS.md`、`docs/unattended-batch-guide.md` 与 `docs/testing.md`。 |

### 3D 游戏与编辑器

**近期验证目标是一个第三人称 3D 物理沙盒。** 在编辑器中摆放地面、斜坡、箱子和出生点，调整碰撞体与刚体参数，保存重开后直接试玩。玩家能移动、跳跃、推箱子，相机跟随角色。停止后回到原文档，再次试玩从相同初始状态开始。

优先建设 3D 能力，仍由工程选择数学、空间变换、物理、ECS 和绘制包。场景保存可编辑数据，工程负责把它们实例化为运行时对象。编辑器分组、空间跟随和生命周期归属分别表达。工程继续拥有 Renderer，图形接口改动由图形开发线负责。

#### 已立项（第一批 + 视口编辑与空间基础组合）

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| 3D-01 | [`verify-3d-math-conventions`](../openspec/changes/archive/2026-12-27-verify-3d-math-conventions/evidence/verification.md) | 已归档 2026-12-27 | `Packages/Math3D` 已固化右手 Y 向上、行向量 TRS、奇异角邻域与 `q/-q` 互通、`[0,1]` 投影及缩放隔离，通过纯 CPU `Math3DTests`、Jolt 真实刚体往返与双后端 `Mesh3D` 回归。 |
| 3D-01b | [`add-unity-sceneview-camera`](../openspec/changes/archive/2026-12-27-add-unity-sceneview-camera/evidence/verification.md) | 已归档 2026-12-27 | 维度无关视口导航输入（键盘轴/`dt`/焦点隔离/指针局部坐标与选中 UUID）与 `Packages/Math3D/SceneViewCamera3D` Unity 风格自由相机（右键自由视角+`WASD/QE`+`Shift/Ctrl` 变速+滚轮调速、`Alt+左键`环绕、中键平移、滚轮缩放、`F`聚焦选中实体与 `CAM2`/32B 热重载保态），双后端 `TestEditorAgentControl` 与 `Math3DTests` 全绿。 |
| 3D-02 | [`generate-scene-component-codecs`](../openspec/changes/archive/2026-12-20-generate-scene-component-codecs/proposal.md) | 已归档 2026-12-20 | 工程和包声明碰撞盒、刚体配置，即可生成读写和字段访问代码，无需运行时反射。 |
| 3D-03 | [`persist-custom-scene-components`](../openspec/changes/archive/2026-12-20-persist-custom-scene-components/proposal.md) | 已归档 2026-12-20 | 自定义组件随实体保存，试玩隔离、重载回退和缺包保留成立，无扩展场景沿用 v1–v3。 |
| 3D-04 | [`edit-custom-scene-components`](../openspec/changes/archive/2026-12-20-edit-custom-scene-components/proposal.md) | 已归档 2026-12-20 | 从 Inspector 添加、编辑和移除组件，未保存参数可直接试玩，重开后值一致。 |
| 3D-05 | [`add-transform-3d-relations`](../openspec/changes/archive/2026-12-27-add-transform-3d-relations/evidence/verification.md) | 已归档 2026-12-27 | 通用场景组件 `String` 字段支持 + `Packages/Math3D/TransformHierarchy3D` 迭代式父子世界变换求解与 `Reparent`（环/自引用/缺失父引用/退化矩阵保护无 NaN）+ `[SceneComponent("transform.parent")]` 接入 `Samples/Mesh3D`（含 `MeshEcs` 与预览包围盒），双后端 `TestReferencedSceneMeshes` 与 `Math3DTests` 全绿。 |
| 3D-06 | [`pick-meshes-in-scene-view`](../openspec/changes/archive/2026-12-27-pick-meshes-in-scene-view/evidence/verification.md) | 已归档 2026-12-27 | 维度无关 `ViewportFrame.RequestSelection` 回调契约（生命周期/试玩/非预览守卫）+ `Packages/Math3D/RayPicking3D` 视口反投影与 AABB/Möller–Trumbore 最近可见网格拾取，接入 `Samples/Mesh3D` 与 Inspector/`F` 聚焦联动且与导航手势零冲突，双后端 `TestEditorAgentControl` 与 `Math3DTests` 全绿。 |
| 3D-10 | [`add-fixed-step-simulation`](../openspec/changes/archive/2026-12-27-add-fixed-step-simulation/evidence/verification.md) | 已归档 2026-12-27 | 维度无关 `FixedStepClock` 与 `GameUpdateContext.Simulation` 会话控制（固定步长、暂停、时间缩放、补帧上限防螺旋退化与试玩独立重置，工程主导更新顺序），`GameInputTests` 与双后端回归全绿。 |
| 3D-11 | [`instantiate-jolt-scene-bodies`](../openspec/changes/archive/2026-12-27-instantiate-jolt-scene-bodies/evidence/verification.md) | 已归档 2026-12-27 | 可选 `Packages/Jolt` 扩展 16 层多形状（`Box`/`Sphere`/`Capsule`）与 `Static`/`Kinematic`/`Dynamic` 场景刚体组件及 `JoltSceneWorld`，实现地面/旋转斜坡/动态体模拟、试玩副本隔离写回与 `PlayLifetime` 释放，`JoltWorkerTests` 与 `NativeModuleTests` 全绿。 |
| 3D-12 | [`add-jolt-spatial-queries`](../openspec/changes/archive/2026-12-27-add-jolt-spatial-queries/evidence/verification.md) | 已归档 2026-12-27 | 可选 `Packages/Jolt` 实现 16 位对象层掩码与 `ignoreBodyId` 过滤的 `Raycast`/`RaycastAll`/`SweepSphere`/`SweepCapsule`/`SweepBox`/`OverlapSphere` 及 `JoltSceneWorld` 实体 UUID 自动关联，`JoltWorkerTests` 与 `NativeModuleTests` 全绿。 |
| 3D-13 | [`add-3d-character-controller`](../openspec/changes/archive/2026-12-27-add-3d-character-controller/evidence/verification.md) | 已归档 2026-12-27 | 维度无关五动作玩法输入（`W/S/A/D/Space`）+ 可选 `Packages/Jolt/CharacterController3D` 与 `[SceneComponent("physics.character")]`，完成落地、30° 斜坡攀爬、65° 陡坡阻挡、固定步长跳跃（30Hz vs 120Hz 一致）、推动动态箱子与试玩隔离，`GameInputTests` 与 `NativeModuleTests` 全绿。 |
| 3D-07 | [`edit-transforms-with-gizmos`](../openspec/changes/archive/2026-12-27-edit-transforms-with-gizmos/evidence/verification.md) | 已归档 2026-12-27 | 扩展维度无关视口拖拽/工具键标志与 `ViewportFrame.RequestTransformEdit`（`Preview`/`Commit`/`Cancel`，2D/3D 共用）+ 可选 `Packages/Math3D/TransformGizmo3D`（三轴命中、父子局部换算、项目侧叠加渲染），接入 `Mesh3D` 与双后端 `TestEditorAgentControl`/`Math3DTests`/`GameInputTests` 全绿。 |
| 3D-14 | [`build-third-person-sandbox`](../openspec/changes/archive/2026-12-27-build-third-person-sandbox/evidence/verification.md) | 已归档 2026-12-27 | 完全在项目侧新增独立 `Samples/PhysicsSandbox3D` 工程及独立构建脚本（`EditorProject.json`、项目自有法线光照着色器、地面/斜坡/动态箱/出生点关卡、自由相机/拾取/Gizmo 与试玩 `JoltSceneWorld` + `CharacterController3D` + 第三人称相机），引擎默认构建与 2D/空工程零物理耦合，双后端 `TestPhysicsSandbox3D` 与 `PhysicsSandboxTests` 全绿。 |
| 3D-15 | [`add-standalone-editor-launcher`](../openspec/changes/archive/2026-12-27-add-standalone-editor-launcher/evidence/verification.md) | 已归档 2026-12-27 | 默认构建产出项目无关、维度无关的独立可执行程序 `CascadedEditor.exe`（必填 `--project`，支持 `EditorProject.json` 自声明 `defaultScene`/`gameAssembly`、`--scene`/`--assembly`/`--backend`/`--headless`、CEF 子进程分派与有序关停），双后端（RelWithDebInfo 与 Debug）通过 `Tools/check_editor_launcher.py` 验证纯 2D（`TwoPass2D`）与 3D 物理沙盒自动打开 `Scenes/Sandbox.scene` 及四类负向行为。 |

上述第一批视口编辑与空间基础 4 项（`3D-01` → `3D-01b` → `3D-05` → `3D-06`）、第二批物理与角色控制核心链 4 项（`3D-10` → `3D-11` → `3D-12` → `3D-13`）与第三批交互可视化与可玩沙盒闭环 3 项（`3D-07` → `3D-14` → `3D-15`）已全部归档完成；后续候选按需推进 `3D-08`（稳定资源身份）与 `3D-09`（Prefab 复用）。

#### 已归档（Unity 风格编辑器工作台与停靠 `Game` 视口）

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| ED-03 | [`refactor-editor-menu-toolbar-and-scene-lifecycle`](../openspec/changes/archive/2026-12-28-refactor-editor-menu-toolbar-and-scene-lifecycle/evidence/verification.md) | 已归档 2026-12-28 | 参考 Unity 重构场景开关与主框架（维度无关，2D/3D 共用）：通用 `IImGui` 菜单/工具栏/焦点原语、顶部主菜单栏（`文件` 新建/打开/保存/另存/关闭、`窗口` 面板显隐与重置默认布局）、顶部居中 `Play / Pause / Step` 工具栏联动 `FixedStepClock.RequestSingleStep()`、移出 Inspector 全局按钮、全局未保存修改确认、Hierarchy/SceneView 空态引导入口与资产浏览器双击 `.scene` 打开，消除硬编码文本偏移测试，通过双配置静默门禁与双后端真桌面 `--interactive` 门禁。 |
| ED-04 | [`add-docked-game-view-panel`](../openspec/changes/archive/2026-12-28-add-docked-game-view-panel/evidence/verification.md) | 已归档 2026-12-28 | 参考 Unity 新增内嵌停靠 `Game` 视口（`sceneId=2`，默认与 `SceneView` 同中央节点页签且显式默认选中 `SceneView`，支持自由拖出并排/浮动）：编辑态按需主相机预览（隐藏时 0 GPU 渲染）与宽高比/分辨率预设（`Free/16:9/16:10/4:3/1280x720` 等比居中信箱显示）、点击 Play 自动切至并聚焦 `Game` 视口（0 弹出窗）、焦点门控键盘输入路由（协同中文 IME 禁用与失焦释放）、Pause/Step 联动与 `SceneView` 试玩期实时只读观察，并保留可选独立 OS 试玩窗模式，通过双配置静默门禁与双后端真桌面 `--interactive` 门禁。 |

#### 已归档（资产类型能力扩展与 Unity 风格双栏资产浏览器）

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| ED-05 | [`extend-asset-type-creation-and-capabilities`](../openspec/changes/archive/2026-12-28-extend-asset-type-creation-and-capabilities/evidence/verification.md) | 已归档 2026-12-28 | 引擎侧扩展维度无关的资源类型创建能力契约（`IAssetCreator` / `AssetTypeCapabilities`）：统一桥接 `[GameAsset]`，内置文件夹、C# 脚本（合法类名校验 + 热重载联动）、空场景（`SceneCodec`）、着色器（`.slang`）创建器并支持可选包/工程扩展；`list-assets` 纯加法暴露 `directories` 显示空文件夹；`asset-authoring` 新增受控 `rename`、`delete` 与静默安全 `reveal` 命令并三处镜像同步，双配置构建、单元/协议/封装/GPU/12 项无头测试与静默门禁全绿。 |
| ED-06 | [`redesign-unity-style-asset-browser`](../openspec/changes/archive/2026-12-28-redesign-unity-style-asset-browser/evidence/verification.md) | 已归档 2026-12-28 | 参照 Unity Project 窗口重做 `EditorWeb` 资产浏览器：左栏纯目录层级树（含空目录与默认折叠 `.shLib`）+ 右栏图标网格/列表内容区与缩放滑块、面包屑导航、高对比度类型内联 SVG 矢量图标、防裁切自绘右键菜单（`创建`/打开/重命名/删除/定位）与非阻塞内联命名/删除确认浮层（零 `window.prompt`/`window.confirm`），100% 兼容既有 DOM 契约、双击打开 `.scene` 与拖拽引用（12/12 无头编辑器套件零修改全绿），并通过双配置静默门禁与双后端真桌面 `--interactive` 门禁及 `1280x720`/`2560x1511` 高清截图人工目检。 |

#### 已归档（Godot 4 混合稳定资源身份与统一 `.scene` 子场景复用）

> **架构裁定（2026-12-28）**：
> 1. **混合资源身份（`3D-08`）**：采用 Godot 4 混合方案——引擎自有结构化文本资产（`.scene`、`[GameAsset]`）将 `"assetGuid"` 直接存于顶层 JSON 文件头（无 `.meta`）；仅外部原生源文件（`.png`/`.obj`/`.slang`/`.wav` 等，排除 `.cs` 与文件夹）按需使用旁路 `.meta`；目录零 `.meta`；引用双写 `{ "guid": "...", "path": "..." }`（兼顾 Git Diff 可读性与路径回退恢复），内存索引不入库并配只读静态校验脚本 `Tools/check_assets.py`。
> 2. **统一 `.scene` 实体集合（`3D-09`）**：采用 Godot 统一场景模型——不区隔 Scene 与 Prefab，不另设 `.prefab` 格式与第二套编解码器；任意 `.scene` 既可独立打开编辑，也可作为子场景模板被其他 `.scene` 多次实例化与递归嵌套（带循环引用检测、通用内部引用重映射与实例级 `overrides` 同步）。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| 3D-08 | [`track-stable-asset-references`](../openspec/changes/archive/2026-12-28-track-stable-asset-references/evidence/verification.md) | 已归档 2026-12-28 | Godot 4 混合资源身份（自有文件头 `assetGuid` + 外部旁路 `.meta` + 目录零 `.meta`）、`AssetIdentityIndex` 冲突/孤儿诊断、`AssetRef<T>` 与 `SceneCodec` v5 双写 `{ guid, path }` 引用及旧版纯路径兼容、受控跨目录 `move` / 副本重签 `DuplicateEntry` 与 `.meta` 自动联动（资产浏览器隐藏 `.meta` 并在右键支持移动到目录），以及只读静态校验脚本 `Tools/check_assets.py`（双配置构建、全量测试与静默门禁全绿）。 |
| 3D-09 | [`instantiate-nested-scenes`](../openspec/changes/archive/2026-12-28-instantiate-nested-scenes/evidence/verification.md) | 已归档 2026-12-28 | 统一 `.scene` 实体集合复用（零 `.prefab` 双轨格式）：单/多实体子 `.scene` 多次实例化、通用内部实体引用重映射（如 `transform.parent` 不串台）、多层递归嵌套与循环引用强拦截、`SceneCodec` v5 `SceneInstanceLink` 覆盖清单与同步/提取/回写/还原/解包（含源 `.scene` 改名移动不断链与缺源保护），以及资产浏览器「实例化到当前场景」/Inspector 集成与试玩隔离（双配置静默门禁与双后端真桌面 `--interactive` 门禁及高清截图目检全绿）。 |

#### 已归档（可选音效引擎包）

> **架构裁定（2026-12-29）**：
> - **可选包隔离 + 自研混音核 + 双载荷 `CAAU`（`.aud`）产物（`AUD-01`）**：参照 `Packages/Jolt` 落地为独立可选包 `Packages/Audio`（零侵入默认构建与无音频/2D 工程）；底层仅用裁剪版 `miniaudio`（`MA_NO_ENGINE` / `MA_NO_NODE_GRAPH`）处理跨平台设备回调与解码，核心无锁混音/Voice 池/虚声道/总线树/DSP/3D 空间化 100% 自研 C++20 并支持无声卡离线确定性渲染验收；参照 `CATX`/`.tex` 与 `CAMH`/`.mesh` 建立 `CAAU`（`.aud`）二进制音频产物（统一头 + 短音效预解码 PCM / 长音频压缩流双载荷），导入参数可选挂入 `3D-08` 旁路 `.meta`。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| AUD-01 | [`add-optional-audio-engine-package`](../openspec/changes/archive/2026-12-29-add-optional-audio-engine-package/evidence/verification.md) | 已归档 2026-12-29 | 独立可选包 `Packages/Audio`（`CascadedAudioNative.dll` + `Cascaded.Audio.dll`，默认引擎构建零音频耦合）、双载荷 `CAAU`（`.aud`）音频导入器（短音效预解码 PCM + 长音频压缩流 + `.meta` 导入配置）、自研 C++20 无锁实时混音核（SPSC 命令队列、64 槽 Voice 池/优先级抢占/虚声道、线程局部 `operator new` 实证零堆分配、防爆音 Ramp、`Master`←`BGM`/`SFX`/`UI`/`Voice`+`Reverb` 总线树、Biquad/Freeverb/Ducking/Limiter、3D 空间化与离线确定性渲染）、C# `SoundCueAsset`/`AudioMixerSnapshotAsset`/`audio.listener`/`audio.source`/`AudioSceneWorld` 试玩隔离与 `Samples/PhysicsSandbox3D` 程序化无版权音效实装（离线音频单测、托管测试、双配置静默门禁与双后端真桌面 `--interactive` 门禁全绿）。 |

#### 已归档（可选运行时 GUI 包）

> **架构裁定（2026-12-29）**：
> - **可选包隔离 + `RmlUi`（MIT）+ `FreeType` + `GPUGraph` 后端无关叠层（`UI-01`）**：参照 `Packages/Jolt` 与 `Packages/Audio` 落地为独立可选包 `Packages/RuntimeUI`（默认引擎构建与无 UI/2D 工程零耦合，不替换编辑器 ImGui/CEF 壳层）；底层采用无浏览器内核/无 JS 引擎的轻量纯 C++ 保留模式引擎 `RmlUi`（通过 `FetchContent` 拉取并静态合并为单 DLL，天然契合人工与 Agent 声明式 Flexbox/CSS 迭代与 MVVM 数据绑定），原生导出后端无关绘制命令与增量几何/纹理缓存，托管层仅借公开 `ViewportFrame.Graph` 契约录制预乘 Alpha + `DrawCall.Scissor` 叠层 `RenderPass`（Vulkan/D3D12 双后端通用）；引擎侧仅补 1 处维度无关 `Game` 视口 `ViewportNavigation` 透传。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| UI-01 | [`add-optional-runtime-ui-package`](../openspec/changes/archive/2026-12-29-add-optional-runtime-ui-package/evidence/verification.md) | 已归档 2026-12-29 | 独立可选包 `Packages/RuntimeUI`（`CascadedRuntimeUiNative.dll` + `Cascaded.RuntimeUI.dll`，默认引擎构建零 UI 耦合）、保留模式几何缓存/预乘 Alpha/`Scissor`/CSS 变换导出与路径穿越沙箱、`GPUGraph` 双后端叠层绘制与 Vulkan/D3D12 像素一致性（`TestRuntimeUiGpu` 实证无 Y 翻转、预乘混合、Scissor 裁剪及非裁剪恢复与零帧延迟点击状态切换）、FreeType 中文字体回退、无重入轮询式 MVVM 双向绑定与事件队列、`Game` 视口信箱指针/`Esc` 透传与玩法输入隔离、`.rml`/`.rcss` 资产模板与热重载、`[SceneComponent("ui.document")]`，以及 `Samples/PhysicsSandbox3D` 游戏内 HUD 与 `Esc` 暂停/音量设置菜单（联动 `AUD-01` 总线）与离线/GPU/双门禁全量验收。 |

#### 已立项（阶段 7：源/产目录严格分离与独立游戏运行时导出）

> **架构裁定（2026-12-29）**：
> 1. **源/产目录一刀切分离（`ASSET-05a`）**：**`CAResources/` 只存引擎运行时绝不直接读取的纯源文件**（`.cs`、`.slang`、`.wav`、`.png`、`.obj` 及源 `.meta`）；**`CAAssets/` 只存引擎运行时会直接使用的全部文件**（含 `.shLib`/`.aud`/`.tex`/`.mesh` 等编译导入产物与 `.scene`/`.cue`/`.mix`/`.mat`/`.rml`/`.rcss` 等引擎原生资产）。精准调整 `.gitignore` 仅忽略机器产物而追踪 `CAAssets/` 原生资产，编辑器与资产浏览器按双根分流读写，`.cue` 直接引用 `.aud`，运行时彻底零依赖 `CAResources/`。
> 2. **精简独立宿主 + 零参清单启动 + 原样打包 `CAAssets/`（`PKG-01`）**：基于 `ASSET-05a` 干净的 `CAAssets/` 边界，新增项目无关、维度无关的原生独立播放器 `Player/CascadedPlayer.exe`（零链接/零加载 `IMGUI`/`IMGUIContext`/`CefWebView`/`WebView2`/`EditorShaders`/`ShaderCompilerSlang` 或任何可选玩法包），通过同目录 `PlayerManifest.json` 支持双击零参启动；补齐 `WindowImpl::GetKeyTransitionCount(InputSource::Mouse)` 与原生独立窗口指针/`Esc` 路由（同时打通独立播放器与编辑器「模式:独立窗」的 RuntimeUI 交互）；`Tools/export_standalone.py` 与编辑器 `文件 → 导出独立游戏` 只需原样复制 `CAAssets/`（零接触 `CAResources/`、零跨目录倒腾）并按需携带可选包，完成首个产品里程碑的完整闭环。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| ASSET-05a | [`separate-source-resources-and-runtime-assets`](../openspec/changes/archive/2026-12-29-separate-source-resources-and-runtime-assets/evidence/verification.md) | 已归档 2026-12-29 | `CAResources/`（纯源文件）与 `CAAssets/`（全部引擎直用文件）彻底分离：`.gitignore` 精准仅忽略机器产物、`.scene`/`.cue`/`.rml`/`.rcss` 归位 `CAAssets/`、`.cue` 直引 `.aud` 且移除 `CAResources/` 后完整可跑、编辑器双根按类型分流创建/保存、`Editor/main.cpp` 无头隔离兼容、`Tools/check_assets.py` 双目录跨界混放拦截与全量双门禁绿过。 |
| PKG-01 | [`add-standalone-player-and-export`](../openspec/changes/archive/2026-12-29-add-standalone-player-and-export/evidence/verification.md) | 已归档 2026-12-29 | 脱离编辑器与源码目录的便携式独立游戏发布闭环：`CascadedPlayer.exe` 零编辑器/CEF/ImGui/WebView2 污染、支持 `PlayerManifest.json` 双击零参启动、原生独立窗口支持完整玩法输入与 RuntimeUI 鼠标/`Esc` 交互（含编辑器「模式:独立窗」）、`Tools/export_standalone.py` 与编辑器菜单一键导出（原样复制 `CAAssets/` 零 `CAResources/` 零倒腾，`PhysicsSandbox3D` 按需携带 `Jolt`/`Audio`/`RuntimeUI`，`TwoPass2D` 零可选包泄漏），并通过 `Tools/check_standalone_player.py` 双后端静默与真桌面 `--interactive` 双门禁验收。 |

#### 已立项（阶段 8：独立工程目录、Engine SDK 与内置工程管理器）

> **架构裁定（2026-12-29）**：
> 1. **引擎 SDK 与独立工程目录物理分离（`PROJ-01`）**：引擎侧提供只读自包含 Engine SDK（`bin/`、`tools/`、`sdk/msbuild/Cascaded.Game.{props,targets}`、`sdk/managed/`、`sdk/packages/{Math3D,Jolt,Audio,RuntimeUI}/`、`templates/{empty,2d,3d}/`）；用户工程可放在硬盘任意目录，通过 `EditorProject.json`（v2，向后兼容 v1）声明默认场景与启用可选包，脚本与热重载产物落工程本地 `.cascaded/`，提供 UI/CLI 共用的 `Tools/cascaded_project.py` 模板新建与构建脚手架，彻底解除开发期对仓库相对路径与手写 `build.py` 的依赖。
> 2. **Godot 式单二进制内置工程管理器（`PROJ-02`）**：不额外维护独立 Hub App，直接双击无参启动 `CascadedEditor.exe`（或显式 `--project-manager`）进入内置 ImGui 工程管理器（最近工程列表持久化、图形化新建工程向导、打开已有外部工程目录、编辑器 `文件 → 工程管理器...` 切换入口），打开/创建后干净拉起 `CascadedEditor.exe --project "<dir>"` 并优雅退出原管理器进程；顺带补齐 ImGui 中文 UI 字形表并保留无头缺目标的非零拦截守卫。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| PROJ-01 | [`decouple-external-project-and-engine-sdk`](../openspec/changes/archive/2026-12-30-decouple-external-project-and-engine-sdk/evidence/verification.md) | 已归档 2026-12-30 | 只读自包含 Engine SDK（`sdk/msbuild/Cascaded.Game.{props,targets}`、`Tools/stage_engine_sdk.py`）、三套开箱即用外部工程模板（`Templates/{Empty,2D,3D}`）与 UI/CLI 共用脚手架（`Tools/cascaded_project.py`）、`EditorProject.json` v2 严格解析与路径越界防护、外部未预编工程冷加载与实时 `.cs`/`.slang` 热重载、`CefHost`/`export_standalone` 只读 SDK 零写入保护，以及双配置 `Tools/check_external_project.py` 10/10 与全量双门禁绿过。 |
| PROJ-02 | [`add-editor-project-manager`](../openspec/changes/archive/2026-12-30-add-editor-project-manager/evidence/verification.md) | 已归档 2026-12-30 | 单二进制双模式内置 ImGui 工程管理器（无参交互或 `--project-manager` 启动、零 CEF 子进程、零 `IImGui` 指纹变化、中文字形 229/229 覆盖零 `?`、`recent_projects.json` 原子持久化与损坏/失效恢复、后台异步新建与构建外部工程、会话环境变量白名单干净进程移交、编辑器 `文件 → 工程管理器...` 切换入口），并通过双配置 `Tools/check_project_manager.py` 静默 + 双后端真桌面 `--interactive` 双门禁与截图目检。 |

#### 已归档（批次 B：资源类型身份策略下放与编辑器通用资源自动重导入/热刷新）

> **架构裁定（2026-12-30）**：
> 1. **类型级身份存储策略（`ASSET-05`）**：将硬编码于 `AssetMeta.cs` 的混合资源身份存储判定下放至 `Scripting.Managed.Assets.AssetTypeCapabilities` 公开契约（`AssetIdentityStorageMode`: `None` / `EmbeddedHeader` / `SidecarMeta` + `AssetIdentityPolicy`），与脚本热重载生命周期联动；内置类型、`[GameAsset]`、可选包与工程统一声明，重命名/复制拦截跨身份策略与跨根目录改后缀，并与 `Tools/check_assets.py` 离线静态校验保持 1:1 对齐（零 C++ 绑定变更）。
> 2. **通用资源自动增量重导入与安全边界热刷新（`ASSET-07`）**：在 `Scripting.Managed.Assets` 提供零业务耦合的 `ISourceAssetReimporter` 与 `AssetHotReloadHub` 契约（内置 `.png → .tex`、`.obj → .mesh`，可选包 `Packages/Audio` 通过公开契约注册 `.wav/.ogg/.mp3/.flac (+ .meta) → .aud`，`Packages/RuntimeUI` 订阅 `.rml`/`.rcss` 实时重载）；编辑器常驻双根监听 `CAResources/` 与 `CAAssets/`，SHA-256 增量缓存落工程本地 `.cascaded/`（只读 SDK 零写入），失败保活旧产物、Play 期延后、脏文档不被覆盖，并自动复用既有 `assets-changed` 事件推送资产浏览器实时刷新。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| ASSET-05 | [`declare-asset-identity-storage-per-type`](../openspec/changes/archive/2026-12-30-declare-asset-identity-storage-per-type/evidence/verification.md) | 已归档 2026-12-30 | 公开 `AssetIdentityStorageMode`/`AssetIdentityPolicy` 与单一解析入口 `ResolveIdentityStorage`、自定义扩展名注册与热重载清理、非法组合拦截、违规 `.meta` 显式诊断、`RenameEntry`/`DuplicateEntry` 跨身份策略与 `EmbeddedHeader` 改后缀守卫，以及 `Tools/check_assets.py`（与 `test_check_assets.py`）离线策略对齐与可选 `EditorProject.json` `assetIdentityPolicies` 校验。 |
| ASSET-07 | [`editor-auto-reimport-and-asset-hot-reload`](../openspec/changes/archive/2026-12-30-editor-auto-reimport-and-asset-hot-reload/evidence/verification.md) | 已归档 2026-12-30 | 编辑器常驻双根监听（`CAResources/` 与 `CAAssets/`）、内置 PNG/OBJ 与可选包 Audio 自动增量重导入（SHA-256 缓存落 `.cascaded/`、只读 SDK 零写入、原子写盘失败保活旧产物与恢复、`I2` 哈希核验安全清理）、资产浏览器自动推送 `assets-changed` 刷新、安全帧边界热重载（Play 期延后、脏 Inspector 保护、`RuntimeUI`/Audio/渲染管线实时刷新）与双配置双门禁全量验收。 |

#### 已归档（批次 C：编辑器关卡搭建核心体验 —— 场景 Undo/Redo、实体行为脚本与资产缩略图）

> **架构裁定（2026-12-30）**：
> 1. **大场景 `O(k)` 可扩展增量事务 Undo/Redo 与 Hierarchy 实体编辑（`ED-07`）**：在 `IImGui` 仅新增两个纯 ImGui 通用原语（`WantTextInput()` 与 `KeyChordPressed(...)`，零编辑器业务耦合）；托管层提供领域无关的公开 `IUndoOperation` / `UndoHistory` 事务栈（步数 + 内存预算双维裁剪、保存基线归零 `Dirty`、`OwnerInstance` 归属清理防热重载 ALC 泄漏）与细粒度纯数据内置 Delta（`TransformDeltaOp` 零 JSON ~96B、`EntityNameDeltaOp`、`ComponentDeltaOp` 单组件差分、`EntityLifecycleOp` 单实体增删，配合 `Scene` `O(1)` ID 索引确保万级实体大场景单步微秒级不重编整场景），补齐顶部「编辑」菜单、Hierarchy 空实体新建/复制/删除（原子清悬空父引用）、Inspector 重命名与焦点路由快捷键（`AssetInspector` 激活时 `Ctrl+Z/Y/S` 自动路由至资产文档）。
> 2. **实体级可挂载 C# 行为脚本（`SCRIPT-01`）**：在 `Scripting.Managed.Scene` 新增公开 `EntityBehavior`（`OnStart` / `OnUpdate` / `OnFixedUpdate` / `OnDestroy`）与 `[EntityScript]` / `[Inspectable]`，`.scene` v5 以纯加法可选 `"scripts"` 数组序列化（无脚本时零字节变更、未知脚本无损保活、联动 `3D-09` 子场景覆盖与 `ED-07` `ScriptDeltaOp` 单脚本增量撤销），由 `GameScriptVersion` 自动发现并隔离换代（零 ALC 泄漏），`EntityBehaviorHost` 在编辑器 Play 试玩副本与独立播放器 `CascadedPlayer.exe` 中统一调度，Inspector 提供「脚本」挂载与字段编辑面板。
> 3. **资产浏览器真实图像缩略图（`ED-08`）**：复用 `EditorService` 本机 HTTP 服务提供严格路径/扩展名/符号链接沙箱隔离的 `GET /api/thumb`（直出 `.png`/`.jpg`/`.bmp`，`CATX` `.tex` 解码下采样 ≤ 128px 编码 PNG，带 ETag `304` 与有界 LRU 缓存），`EditorWeb` 懒加载渲染、失败优雅回退既有 SVG 并随 `assets-changed` 自动刷新版本，零 C++ 改动且 100% 保持既有 DOM 契约。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| ED-07 | [`add-scene-undo-redo-and-hierarchy-editing`](../openspec/changes/archive/2026-12-30-add-scene-undo-redo-and-hierarchy-editing/evidence/verification.md) | 已归档 2026-12-30 | 通用 `IImGui` 输入原语（`WantTextInput` / `KeyChordPressed`）、公开 `IUndoOperation` / `UndoHistory` 双维预算事务栈与 `O(k)` 细粒度场景 Delta（万级实体单实体压测零整场景重建、Gizmo 合并单步、退回保存基线清 `Dirty`、热重载按属主清理）、顶部「编辑」菜单、Hierarchy 新建/复制/删除实体（原子清悬空父引用）、Inspector 实体重命名与焦点路由快捷键，及双配置双门禁全绿。 |
| SCRIPT-01 | [`add-entity-script-behaviors`](../openspec/changes/archive/2026-12-30-add-entity-script-behaviors/evidence/verification.md) | 已归档 2026-12-30 | `EntityBehavior` 公开基类与版本隔离自动发现（零 ALC 泄漏）、`.scene` v5 纯加法 `"scripts"` 序列化（无脚本字节兼容、未知脚本保活、`3D-09` 子场景覆盖联动）、`FixedStepClock.SingleStepRequestCount` 与 `EntityBehaviorHost` 编辑器试玩/独立播放器统一调度（含 Pause/Step、单脚本异常隔离与编辑态零执行）、Inspector「脚本」面板（联动 `ED-07` `ScriptDeltaOp` 撤销栈）与 `builtin.entity-behavior` 模板，通过双配置 `check_external_project.py`（`BehaviorApp` + `CascadedPlayer.exe`）与双门禁全绿。 |
| ED-08 | [`add-asset-browser-image-thumbnails`](../openspec/changes/archive/2026-12-30-add-asset-browser-image-thumbnails/evidence/verification.md) | 已归档 2026-12-30 | 本机受限只读 `GET`/`HEAD /api/thumb`（纯托管线程安全读取缓存双根、零后台线程原生调用、严格路径穿越/符号链接/受限目录/非图像后缀拦截、`.png`/`.jpg`/`.bmp` 直出与 `CATX` `.tex` ≤ 128px 等比箱滤波下采样 PNG 编码、`ETag` `304` 与有界 64 项 LRU 缓存）、`EditorWeb` 网格/列表懒加载 `img.tile-thumb`（`draggable=false` + `pointer-events: none` 不干扰拖放、损坏自动回退 SVG、`assets-changed` 联动刷新），及 `AssetThumbnailTests`、`TestCefWebPanel`、双配置实时 HTTP 校验与双门禁全绿。 |

#### 已归档（SDK 交付体验打磨：RuntimeUI 默认资源、自包含文档与外部双后端真交互闭环）

> **背景与架构裁定（2026-12-30，依据外部 Demo 审查反馈）**：
> 外部开发者仅凭只读 Engine SDK 启用 `Packages/RuntimeUI` 时，面临默认着色器未随 SDK 分发、渲染文档新旧入口冲突（`Register` vs `RegisterGraph`）、SDK 内缺少自包含接入文档，以及外部工程验收仅检 DLL 未检真画面与真交互四处盲区。本项不破坏包隔离、不引入任何对自绘 HUD 或内存文档的误拦截，以纯加法方式打通“仅凭只读 SDK 新建 → 渲染中文按钮/滑块 HUD → 双后端 `CascadedPlayer.exe` 交互与离屏后处理合成”闭环。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| SDK-01 | [`polish-runtimeui-sdk-and-onboarding`](../openspec/changes/archive/2026-12-30-polish-runtimeui-sdk-and-onboarding/evidence/verification.md) | 已归档 2026-12-30 | `Packages/RuntimeUI/Resources/Shaders/RuntimeUi.slang` 单一真相源随只读 SDK 分发并在 `cascaded_project.py new --packages RuntimeUI` 自动落位（未选包零污染）；统一 `docs/project-rendering.md`（`RegisterGraph` 主路径）、扩充一页式 `Packages/RuntimeUI/README.md` 与 `docs/sdk-quickstart.md` 并随 SDK 打包至 `sdk/docs/`；`RuntimeUiGpuRenderer.RenderToTarget` 离屏目标渲染重载及双后端空帧透明清屏回归；以及 `check_external_project.py` `[7e/10]` 在仓库外仅用只读 SDK 完成 Vulkan & D3D12 双后端中文按钮/滑块 HUD 首帧像素、拖动回写、Resize、会话重启单次触发与只读 SDK 零写入端到端验收。 |

#### 已立项（编辑器零手改 JSON 关卡搭建与调试闭环）

> **背景与架构裁定（2026-12-30）**：
> 继批次 C（`ED-07`/`SCRIPT-01`/`ED-08`）落地后，优先补齐编辑器通用关卡搭建与调试闭环（具体 3D/2D 渲染组件延后）：`IImGui` 仅增量暴露 4 个纯 Dear ImGui 拖放与缩进原语（经 `--update-methods` 仅增 4 槽、零编辑器耦合）；托管层建立单一 TRS 数学核与 `transform.parent` 规范契约（规范字段 `"ParentId"`、加载期安全兼容历史单别名并拦截冲突、专用托管路由防绕过造环、残差校验拒绝不可表示剪切），加固 `SceneInstancing` 全引用闭包撤销与跨实例回写拦截，升级迭代式树形可拖拽 Hierarchy；Inspector 补齐 `Parent`/`Camera`/`MeshRenderer` 的零 JSON 增删改与纯数据增量撤销；升级 512 条有界结构化 `Console` 面板；并经 `ViewportFrame.Snap` 提供维度无关的增量吸附契约与真实 Preview 消费闭环。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| ED-09 | [`2026-12-30-add-editor-hierarchy-inspector-and-console`](../openspec/changes/archive/2026-12-30-add-editor-hierarchy-inspector-and-console/evidence/verification.md) | ED-07、SCRIPT-01、3D-09（**已归档**） | 通用 `IImGui` 拖放/缩进原语（方法锁仅增 4 槽至 603，双配置双后端实测 UTF-8/空载荷拖放投递与缩进位移）与 363 汉字 + `⚠` 静态全覆盖；`SceneTransformMath`/`SceneParentLinks` 规范 `"ParentId"` 契约、原子迁移、`v99` 只读与剪切/`NaN` 拒绝、专用托管路由防绕过造环与删除父实体原子清理；`SceneInstancing` 全引用闭包撤销、写盘失败回滚与跨实例外链+局部变换双防线拦截；迭代式树形拖拽 Hierarchy（兼容 `PhysicsSandbox3D` 父子行序）与搜索折叠恢复；Inspector 增删改 `Parent`/`Camera`/`MeshRenderer` 与纯数据增量撤销（含连续编辑合并与 GUID 同步）；512 条有界结构化 `Console`（UTF-16 代理对安全截断，稳态 `0.3~0.9 B/帧`）；维度无关 `ViewportFrame.Snap` 增量吸附与真实 Preview 消费；双配置构建、全量回归与双后端真桌面 `--interactive` 双门禁全绿。 |

#### 已归档（源-产强绑定、无源只读直通与资产缓存服）

> **背景与架构裁定（2026-12-31）**：
> 承接 `3D-08`、`ASSET-05a`、`ASSET-05` 与 `ASSET-07`，面向稀疏检出与中大型团队资产服务器协作，**不采用源-产断连模式**，而是在工程根目录建立可入库的 `<project>/AssetArtifacts.json`（不污染 `CAResources/`、`CAAssets/` 与独立发布包），以确定性 `(platform, assetGuid, importHash)` 绑定源素材与导入产物；提供公开 `IArtifactCacheBackend`（内置文件系统/共享盘 + 标准 HTTP 缓存与参考服务端 `Tools/artifact_cache_server.py`，全量拉取强制校验 `productSha256`，严禁明文密钥入库）；打通无源稀疏检出全链路（`Editor/Main.cpp`、`EditorService`、`EditorAssetReimporter`、`AssetIdentityIndex`、`check_assets.py`、`CascadedPlayer`），并升级资产浏览器在保持 `{ path, kind }` 列表契约前提下于 `asset-details` 展示源-产状态、支持无源 `.mesh` 放置及只读重导提示（零 C++ 绑定/方法锁改动）。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| ASSET-06 | [`decouple-source-files-and-artifact-cache`](../openspec/changes/archive/2026-12-31-decouple-source-files-and-artifact-cache/evidence/verification.md) | 已归档 2026-12-31 | 工程根 `AssetArtifacts.json` 强绑定清单（严格机器产物所有权、UTF-8 码点序与 C#/Python 逐字节一致 `importHash`）与统一 GUID 权威（后补 `.meta` 复用、1:1 逻辑合并、冲突 `E_ARTIFACT_GUID_MISMATCH` 拒覆写）；可插拔 `IArtifactCacheBackend`（共享目录 + 真实 HTTP `artifact_cache_server.py` 鉴权/`409` 防投毒/冷 L1 读穿命中/强制哈希+长度验签/L1 坏块回退 L2/离线降级 + 拒明文密钥 `E_INSECURE_CACHE_CONFIG`）；稀疏无源工程全链路解耦（`Editor/Main.cpp`、`ProjectManager`、`EditorService`、真实 GUID 消费链 Scene/AssetRef/Audio/独立导出、`EditorAssetReimporter` 启动自动水合与 `I2` 实时删除同步清清单防重启复活、`cascaded_project.py sync-artifacts`、`check_assets.py --verify-artifact-hashes`、保留原生运行时资产与预编程序集/着色器且 `CascadedPlayer` 零清单）；资产浏览器 `{ path, kind }` 零回归 + 后端 `AssetAuthoring` 只读产物及父目录守卫 + `asset-details`（含 `product-missing` 合法例外）+ 异步 `reimport-artifact`/`sync-artifact` 与无源 `.mesh` `add-mesh`，及双配置构建、全量双门禁与双独立复审全绿。 |

#### 已归档（批次 D：编辑器发布设置与资产裁剪 + 编辑器进阶关卡效率）

> **背景与架构裁定（2026-12-31）**：
> 承接 `PKG-01`、`ASSET-06` 与 `ED-09`，并行补齐“独立发布可配置/可瘦身”与“日常搭场景高频效率”两块底座能力：
> 1. **编辑器内置发布设置与引用闭包裁剪（`PKG-02`）**：零 C++ 绑定改动；在 `EditorProject.json` 新增纯加法 `"publish"` 节并与 CLI 参数统一优先级和路径/非导出非空目录/Junction 安全校验；`Tools/export_standalone.py` 基于入口场景、`includedScenes`、`alwaysInclude`、项目资产身份策略与 `ASSET-06` GUID 索引执行只读 BFS 引用闭包裁剪（覆盖 `.scene`/`.mat`/自定义 `[GameAsset]`/`.cue`/`.mix`/`.rml`/`.rcss`）并输出 `EXPORT_PROGRESS` 流式进度与 `--report-json` 裁剪报告；编辑器内置「发布设置与打包...」弹窗非阻塞展示进度与瘦身对比；`Player/Main.cpp` 与 `Host.cs`/`GameSession.cs` 配合向后兼容可选 `windowTitle` 与无边框 `fullscreen`（`--headless` 忽略全屏）。
> 2. **跨面板拖放实例化、Hierarchy 多选批量撤销与偏好持久化（`ED-10`）**：`IImGui` 仅新增 1 个纯 Dear ImGui 原语 `KeyModifiers()`（`binding-methods.lock` 603 → 604，零编辑器语义）；复用既有 `asset-authoring` `drag` + `EmbeddedPress()` 票据通道支持分根与单根工程从资产浏览器拖放 `.scene`（带实例覆盖持久化）/无源 `.mesh`/`.obj` 至 Hierarchy/SceneView（保持 Inspector `ReferenceFields` 高优先级零回归）；Hierarchy 支持 `Ctrl`/`Shift` 多选与单步 `O(k)` 原子批量删除/复制/改父（全批先验环与 TRS 剪切）/批量位移；新增 dirty-only 防抖原子 `<project>/.cascaded/editor_prefs.json` 偏好持久化（未修改零写入、损坏/Junction 安全降级、`CASCADED_EDITOR_NO_PREFS=1` 隔离）。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| PKG-02 | [`add-publish-settings-and-asset-pruning`](../openspec/changes/archive/2026-12-31-add-publish-settings-and-asset-pruning/evidence/verification.md) | 已归档 2026-12-31 | `EditorProject.json` `"publish"` 节无损持久化与 C#/Python 统一安全校验；`Tools/export_standalone.py --prune-assets` 确定性引用闭包裁剪（联动 `ASSET-06` GUID 索引、防环终止、缺失种子 fail-closed、零清单/零源污染、`--report-json` 统计报告）；`Player/Main.cpp` 可选 `windowTitle`/`fullscreen`（`--headless` 安全忽略）；编辑器「发布设置与打包...」弹窗与流式进度反馈（零 C++ 绑定改动、中文全字形覆盖）；双配置构建、端到端裁剪后 `CascadedPlayer.exe` 双后端渲染与双门禁全绿。 |
| ED-10 | [`add-editor-multi-select-asset-drop-and-prefs`](../openspec/changes/archive/2026-12-31-add-editor-multi-select-asset-drop-and-prefs/evidence/verification.md) | 已归档 2026-12-31 | 纯 ImGui 原语 `IImGui::KeyModifiers()`（方法锁 603 → 604，零耦合）；资产浏览器跨面板拖放 `.scene`/无源 `.mesh`（双写 `MeshGuid`）/ `.obj` 至 Hierarchy 行、根投放区或 SceneView 单步可撤销实例化（且 `ReferenceFields` 字段拖放零回归）；Hierarchy `Ctrl`/`Shift` 多选与单步 `O(k)` 原子批量删除/顶层去重复制/全批先验改父/多选批量位移；dirty-only 防抖原子 `<project>/.cascaded/editor_prefs.json`（吸附/相机速度/Console 过滤/改父保持位姿/面板显隐，未修改零写入、损坏与 Junction 安全降级）；双配置构建、双后端 `TestImGuiBinding` 修饰键 FFI 断言、406 字形静态覆盖与双门禁全绿。 |

#### 已归档（批次 E：托管 Runtime/Editor 硬拆分、导出程序集剔除与独立可装卸自制 Profiler）

> **背景与架构裁定（2026-12-31）**：
> 承接 `PKG-02`、`PROJ-01` 与 `P1`–`P3a`，按 `PKG-03` → `P4` → `P5` 顺序一并推进托管隔离、可配置导出剔除与独立可装卸性能采集闭环：
> 1. **托管 Runtime/Editor 硬拆分与导出期三通道静态依赖护栏（`PKG-03`）**：将 `Scripting.Managed.dll` 精简为纯运行时程序集（移除 `Editor/**`、6 个 ImGui/WebView 探针、7 个编辑器绑定与 `Microsoft.Web.WebView2` 引用，同步消除 `GameScripts.deps.json` 的 WebView2 传递泄漏）；新增单向依赖的 `Scripting.Editor.dll` 经 `IEditorHostBridge` 动态挂接（`interface-ids.lock` / `binding-methods.lock` 604 槽与 ABI v13 零变更）；在 `EditorProject.json` `"publish"` 与 `export_standalone.py` 新增 `profile`（`release`/`development`）、`excludeAssemblies`、`includeModules`、`excludeModules` 及纯 Python 标准库三通道静态依赖审计（PE Import + ECMA-335 `AssemblyRef`/`ModuleRef` + `.deps.json`）fail-closed 护栏。
> 2. **独立可装卸 `Profiler_Builtin.dll`、离线 CLI/HTML 与编辑器可选薄入口（`P4`）**：依托 `caprof::IBackend`/`IRuntime` 将内置采集器构建为独立 `SHARED` DLL（版本化 C ABI 工厂动态 `LoadLibraryW`/`FreeLibrary`，严格 `Stop` → `Drain` 归零后卸载，排空超时保活所有权）；每线程有界预分配无锁热路径 + `CAPF` v1.0 格式 + 纯标准库 `Tools/profiler_cli.py` + 零外链 BigInt 自包含 HTML；`release` 导出包默认零携带、`development` 包可按 `PKG-03` 规则携带并用 `--profile-out` 离线抓取；在 `Scripting.Editor.dll` 中通过 4 方法窄契约 `IProfilerControl` 提供可选编辑器「性能采集」入口，模块缺失优雅置灰。
> 3. **双后端显式 GPU 计时执行级关联与诚实时钟校准（`P5`）**：不改普通 `ExecuteGraph`（严格通过 `check_gpu_timing.py` 与 `check_interface_encapsulation.py`），在 `CRenderBackend` 增量新增非纯虚可选 `GetBackendIdentity()` / `SampleClockCalibration()`（D3D12 `GetClockCalibration` / Vulkan 可选 `VK_KHR_calibrated_timestamps`），以抗复用复合主键将 `ExecuteGraphTimed` + `IGPUGraphTiming` 深拷贝记入 `CAPF` v1.1 扩展段（兼容 v1.0），在 CLI 与离线 HTML 实现有证据对齐与无校准分轨并列展示。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| PKG-03 | [`2027-01-01-split-managed-runtime-editor-and-assembly-pruning`](../openspec/changes/archive/2027-01-01-split-managed-runtime-editor-and-assembly-pruning/evidence/verification.md) | 已归档（2027-01-01） | 纯运行时 `Scripting.Managed.dll` 与单向依赖 `Scripting.Editor.dll` 硬拆分（零 WebView2 泄漏、零锁变更、缺包 fail-closed）；`profile` / `excludeAssemblies` / `includeModules` / `excludeModules` 规则；三通道静态依赖审计（PE + ECMA-335 + `.deps.json`）；双配置构建、双复审与双门禁全绿。 |
| P4 | [`2027-01-01-add-builtin-profiler-capture`](../openspec/changes/archive/2027-01-01-add-builtin-profiler-capture/evidence/verification.md) | 已归档（2027-01-01） | 独立可装卸 `Profiler_Builtin.dll`（反复装载/排空/`FreeLibrary` 后 `GetModuleHandleW == nullptr`、排空超时保活）；多线程有界无锁压测；`CAPF` v1.0 与 `Tools/profiler_cli.py`；零外链 BigInt XSS 安全离线 HTML；`IProfilerControl` 薄入口与 `development` `--profile-out`；双复审与双门禁全绿。 |
| P5 | [`2027-01-01-correlate-gpu-graph-timings`](../openspec/changes/archive/2027-01-01-correlate-gpu-graph-timings/evidence/verification.md) | 已归档（2027-01-01） | 非纯虚可选 `GetBackendIdentity()` / `SampleClockCalibration()`（D3D12 + Vulkan 实测硬件校准 `valid=True`，零新增 PE 导出、普通 `ExecuteGraph` 零改动）；执行级复合主键与宿主门控防卸载后访问；`CAPF` v1.1 与诚实多时间域展示；双后端三组对照、双复审与双门禁全绿。 |

#### 已归档（批次 F：通用引擎命令总线与 CLI、引擎语义实时性能监视器与 RuntimeUI GPU 合批重构）

> **背景与架构裁定（2027-01-01）**：
> 承接批次 E 与前期审视结论，从根上补齐三块长期高频底座能力，并严守低耦合、零外部浏览器弹窗与职责边界；同批落地零抢焦点后台非激活交互通道（`WindowInputEndpoint::SetSyntheticInputIsolated` + `IWindowEnumeration::SetNoActivateMode` + `--background-input`），双后端全量交互门禁全程零抢占 OS 前景焦点通过：
> 1. **通用自注册引擎命令总线、CVar 与统一薄 CLI（`CLI-01`）**：独立原生基础库 `ICommandRegistry`（命令、参数 Schema 与 `CVar` 注册/注销/自省/主线程安全派发），经窄接口 `ICommandBus`（宿主 ID 20，纯只读查看 + 标量执行规避字符串双调用，按 `GameScriptVersion` 实例隔离托管清理）向 C# 暴露；单用户 SDDL Windows 命名管道 + JSON-RPC 2.0 多实例直连与 `PlayerManifest.json` `profile` 发布隔离；零业务硬编码薄 CLI `Tools/cascaded.py`（`cascaded.cmd`）与编辑器 `Ctrl+Shift+P` 命令面板。
> 2. **编辑器内原生引擎语义实时性能监视器（`P6`）**：定位区别于 Tracy，零外部浏览器弹窗、零耦合 `CascadedPlayer`；基于 `IProfilerControl::TelemetryJson()` 与 8 个零领域耦合 `IImGui` 通用原语（含 `IsWindowFocused`、`StackedBarChart`）在编辑器内提供可停靠「性能监视器」：300 帧堆叠柱图、点击冻结/聚焦态方向键单帧步进、`EntityBehaviorHost` 真实逐实例耗时归因与点击行 `SetSingleSelection` 直选并聚焦 Inspector、诚实遵循 `CASCADED_GPU_MEMORY_STATS=1` 默认关闭规范的显存快照及 `monitor.*` CLI 命令。
> 3. **RuntimeUI GPU 渲染桥合批与单图上传重构（`UI-PERF`）**：零 C++ 绑定锁改动；重构 `Packages/RuntimeUI/RuntimeUiGpuRenderer.cs` 并同步升级包内与 `Samples/PhysicsSandbox3D` 两处 `RuntimeUi.slang`，将上传全部并入当帧 `frame.Graph`（`ReadOnlySpan<byte>` 精确切片、额外同步提交归零），改用单一 2× 扩容 `StructuredBuffer<UiDrawData>` + 4B 逐实例 `TEXCOORD1` 索引、按纹理缓存 `ShaderStruct` 与连续同纹理 `DrawCallBatch` 合批（含负坐标 `Scissor` 精确端点裁剪与实例级反射缓存）。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| CLI-01 | [`2027-01-01-add-engine-command-bus-and-cli`](../openspec/changes/archive/2027-01-01-add-engine-command-bus-and-cli/evidence/verification.md) | 已归档（2027-01-01） | 独立自注册 `ICommandRegistry` + `CVar` + `ICommandBus`（宿主 ID 20，纯只读查看/标量执行，托管热重载隔离）；单用户 Named Pipe JSON-RPC 2.0 多实例发现与 `release`/`development` 发布隔离；零硬编码薄 CLI `Tools/cascaded.py`（含 `rc=5` 超时与对抗边界回归）；双配置构建、双独立复审与双后端交互门禁全绿。 |
| P6 | [`2027-01-01-add-editor-engine-stats-monitor`](../openspec/changes/archive/2027-01-01-add-editor-engine-stats-monitor/evidence/verification.md) | 已归档（2027-01-01） | 零外部浏览器弹窗、零耦合 `CascadedPlayer` 的编辑器内原生实时「性能监视器」（8 个零领域耦合 `IImGui` 原语、300 帧聚合+CSV 均耗 `0.0783 ms`、真实 `EntityBehavior` 归因与点击行直选并聚焦 Inspector、显存 `disabled`/`ok` 诚实回报、`monitor.*` 命令、普通 `ExecuteGraph` 零计时污染）；双配置构建、双独立复审与双后端零抢焦点交互门禁（13/13 + 13/13 及 `12/13/14` 截图目视核验）全绿。 |
| UI-PERF | [`2027-01-01-optimize-runtime-ui-gpu-renderer`](../openspec/changes/archive/2027-01-01-optimize-runtime-ui-gpu-renderer/evidence/verification.md) | 已归档（2027-01-01） | 零 C++ 锁变更重构 `RuntimeUiGpuRenderer.cs` 并同步升级两处 `RuntimeUi.slang`；220+ 动态控件双配置双后端压测稳态 `draws=222, batches=1, extraUploads=0, shaderStructAllocs=0`、负坐标 `Scissor` 与屏外剔除像素断言通过、Vulkan/D3D12 全部 6 帧 `max_diff=0`；`check_standalone_player.py`、`check_external_project.py`（10/10 含 `7e`）、双独立复审与双后端交互门禁全绿。 |

#### 已归档（批次 G：编辑器百毫秒长帧治理、播放器后台交互通道与动态 CJK 字形图集）

> **背景与架构裁定（2027-01-01）**：
> 在切入动画管线之前，先用刚落地的 `P4/P5/P6` 性能工具链与零抢焦点后台通道集中收口三项长期底座挂账（零 `CA_BIND()` 绑定锁变更）：
> 1. **编辑器偶发百毫秒长帧诊断与治理（`PERF-01`）**：严格按「先测后改」沉淀 `Tools/check_editor_frame_pacing.py`（冷启动 vs 稳态、空场景 vs `PhysicsSandbox3D`、CEF 资产页 vs 空白页、静止 vs 脚本热重载对照），利用 `Profiler_Builtin` `CAPF` 实测归因消除 `Editor.ServiceTick`/`ServiceEvents`/`AdvanceScripts`/`CefPump`/`contextWait`/`executor.resources` 主线程同步阻塞，不以限帧或关面板遮羞，清账 `docs/backlog.md` `[2026-12-17]`。
> 2. **独立播放器对称后台交互通道与 ImGui 动态 CJK 字形图集（`ED-11`）**：将 `CascadedEditor` 已验证的 `--no-activate`/`--background-input` 通道对称扩展到 `CascadedPlayer.exe` 与 `check_standalone_player.py --interactive`（默认 `release` 保持零管道暴露，后台模式以 `player.screenshot` 替代遮挡敏感抓屏并全程断言零抢焦点）；在 `IMGUIContext`（ImGui `1.91.6`）实现按需 UTF-8 非 ASCII 码点追踪、帧前安全重建图集与当帧 `GPUGraph` 同图上传，彻底告别手工维护字表与生僻字/用户中文名 `?` 缺字，清账 `docs/backlog.md` `[2026-11-30]`。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| PERF-01 | [`2027-01-01-diagnose-and-fix-editor-long-frames`](../openspec/changes/archive/2027-01-01-diagnose-and-fix-editor-long-frames/evidence/verification.md) | 已归档（2027-01-01） | 零抢焦点 `Tools/check_editor_frame_pacing.py` 7 场景 × 30s 稳态对照与 128 MiB 无损 CAPF 归因；落地 `.shlib` 元数据缓存（`Editor.ServiceEvents` P95 `15–17 ms → 0.059–0.089 ms`）、`CefPanelHost.WriteBlock` 无读数早退与 `SandboxRenderer` 网格/参数缓存+动态缓冲差量跳过+同图合并上传（`Editor.RenderDocument` `5.10 → 0.96–1.36 ms/f`）；全部 7 场景稳态 `>50 ms = 0`、`>=100 ms = 0`、`focus_stolen = 0`；双配置构建、双复审与双门禁全绿并已移入 `backlog` 已解决记录。 |
| ED-11 | [`2027-01-01-unify-background-interactive-and-dynamic-cjk`](../openspec/changes/archive/2027-01-01-unify-background-interactive-and-dynamic-cjk/evidence/verification.md) | 已归档（2027-01-01） | `CascadedPlayer.exe` 显式门控 `--no-activate`/`--background-input` + `player.screenshot`（`release` 零管道暴露真值表全项通过）与 `check_standalone_player.py --interactive`（默认后台 0 抢焦点 + 显式 `--input-mode foreground`）双后端全绿；`TestWindowBackgroundIsolation`（含 `GetKeyTransitionCount`、隔离态拒 OS 干扰与解除恢复）双配置通过；`IMGUIContext` 按需动态 CJK 字形图集与双后端/双配置 `TestImGuiDynamicCjk`（`饕餮鎏` 像素非 `?`/非白块、稳态 0 重建）全绿并已移入 `backlog` 已解决记录。 |

#### 已归档（批次 H：前后端分离模型/动画导入管线、1:N 子资产与双后端 GPU 蒙皮）

> **背景与架构裁定（2027-01-01）**：
> 紧接批次 G 推进骨骼动画与现代 3D 模型资产闭环，采用 **前后端彻底分离** 与 **纯托管可选包** 路线（全程零 C++ `CA_BIND()` 绑定锁变更）：
> 1. **前后端分离导入管线、glTF 2.0 前端与 `1:N` 子资产模型（`ANIM-01`）**：将模型导入重构为 `IModelFormatParser`（格式前端：新增纯 C# 零重依赖 `GltfFormatParser` 并将既有 `.obj` 收敛为薄前端 `ObjFormatParser`，未来 `.fbx` 仅需新增前端）→ `ImportedSceneIR`（统一中间表示，含外部 `.bin`/贴图依赖追踪）→ `ModelAssetCompiler`（全格式唯一编译后端，支持静态/骨骼/纯动作三形态、`importAsStatic` 与跨文件 `targetSkeletonGuid` 关节重映射）；严守 `ASSET-06` 禁令不将 `.scene`/`.mat` 写进 `AssetArtifacts.json`，受管二进制子产物严格限定为 `.mesh`/`.skel`/`.anim`/`.tex`；`.mesh`（`CAMH` v2 向后兼容）预留光追友好的分离 `Position-Only` 流、Submesh `Opaque/AlphaTest/DoubleSided` 标志与可选 24B `SkinStream`，新增拓扑序 `.skel`（`CASK`）与 SoA `.anim`（`CAAN`，含 `CubicSpline` 三元组）；全链向后兼容升级 `ASSET-06`（C# 清单/身份索引/引用校验 + Python `asset_artifact_manifest.py`/`cascaded_project.py`）支持 `(sourcePath, subAssetKey)` `1:N` 稳定 GUID、整源删除 vs 重导子键差集 `I2` 安全清理与稀疏工程校验；资产浏览器默认折叠多产物源卡片，支持展开子资产直接拖放、搜索直达与右键「提取独立副本（Extract）」，联动 `PKG-02` 单剪辑粒度裁剪。
> 2. **可选动画运行时包与双后端 GPU 蒙皮（`ANIM-02`）**：新增纯托管可选包 `Packages/Animation`（`Cascaded.Animation.dll`，接入 `stage_engine_sdk.py` 与 `cascaded_project.py`，2D/静态 3D 工程零载荷且可经 `PKG-03` 裁剪），采用标准 `AssetRef<T>` 双写引用提供 `SkinnedMeshRenderer`/`Animator`、O(1) 游标 SoA 采样（`Step` 左闭右开/`Linear` 最短路径 `Slerp`/`CubicSpline` 三元组 Hermite）、Crossfade、跨循环边界事件、骨骼挂点 `TryGetBoneWorldMatrix`；在 `ScriptTaskScope` 补齐通用分块并行原语 `ParallelFor`（零绑定锁变更）支撑多核无递归拓扑 FK（统一行向量约定与单次 GPU 转置上传）；单一 2× 扩容 `StructuredBuffer<float4x4>` 同图合并上传（零额外同步提交）与双后端 `SkinnedLit.slang`（两个 `eR32_UInt` 属性解包 4 关节索引、零 C++ RHI 改动、CPU 参考真值 + Vulkan/D3D12 像素双验）、Inspector 非破坏性剪辑预览与独立播放器端到端验证。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| ANIM-01 | [`2027-01-01-add-gltf-import-and-skeletal-assets`](../openspec/changes/archive/2027-01-01-add-gltf-import-and-skeletal-assets/evidence/verification.md) | 已归档（2027-01-01） | `IModelFormatParser → ImportedSceneIR → ModelAssetCompiler` 前后端解耦（`.obj` 薄前端零回归 + 纯 C# `.gltf`/`.glb` 静态/骨骼/纯动作三形态与外部 `.bin`/贴图依赖失效）；严守 `.scene`/`.mat` 禁令；`CAMH` v2（分离位置流/Submesh 标志/24B `SkinStream`）+ `CASK`（`.skel`）+ `CAAN`（`.anim`）与 `AssetRef`/`ReferenceFields` 二进制校验；全链（C#/Python）`1:N` 稳定 GUID、重命名迁移与整源/差集 `I2` 清理及 `targetSkeletonGuid` 重映射；资产浏览器默认折叠/展开拖放/搜索/`importSettings`/Extract 副本与 `PKG-02` 单剪辑粒度裁剪；`GameInputTests`（8 套）与 `check_external_project.py`（10/10）、双复审与双门禁全绿（零绑定锁变更）。 |
| ANIM-02 | [`2027-01-01-add-skeletal-animation-and-gpu-skinning`](../openspec/changes/archive/2027-01-01-add-skeletal-animation-and-gpu-skinning/evidence/verification.md) | 已归档（2027-01-01） | 可选包 `Packages/Animation`（`Cascaded.Animation.dll`，接入 `stage_engine_sdk.py` & `cascaded_project.py`、零绑定锁变更与 `PKG-03` 零泄漏）；`AssetRef<T>` 双写引用、`Step`/`Linear`/`CubicSpline` 采样、Crossfade、跨循环 0 B 分配边界事件、骨骼挂点与真实 `ScriptTaskScope.ParallelFor` 多核拓扑 FK；单 `StructuredBuffer` 动态 2× 扩容（`256 → 512`）同图合并上传（`extraSubmits=0, structAllocs=0`）与双后端 `SkinnedLit.slang` GPU 蒙皮（`bind`/`rot`/`fade`/`unbound`/`old` 像素级双后端一致）；非破坏性 Inspector `SliderFloat` + `ViewportFrame.AnimationPreview` 预览与 `CascadedPlayer.exe`（`--headless` + `--background-input`）双配置双复审全绿。 |

#### 已归档（批次 I：Code-First 虚幻级动画管道与只读拓扑图 + 基础前向 PBR 光照与阴影）

> **背景与架构裁定（2027-01-01）**：
> 承接批次 H（`ANIM-01`/`ANIM-02`）闭环，按「Code-First 高效协作 + 简洁务实前向渲染」原则并行推进两项纯托管可选包能力（全程零 C++ `CA_BIND()` 绑定锁变更）：
> 1. **Code-First 虚幻级动画运行时与只读实时拓扑监视器（`ANIM-03`）**：不做高维护成本的可视化节点连线编辑器，以强类型声明式 C# `AnimStateMachine<TState>`（`[CallerArgumentExpression]` 自动捕获条件文案 + `ValidateTopology()` 体检）为唯一真相源；在 `Packages/Animation` 内补齐虚幻式姿态管道原语（`BlendSpace1D`+`SyncMarker`、`AvatarMask` 分层/Additive、`AnimMontage`/`MontageSlot`、`Inertializer` 五次多项式单分支惯性打断、`AnimNotifyState` 打断必 `End`、Component-Space `TwoBoneIK`/`LookAt`）；通过零耦合只读快照契约提供 `CLI-01` `anim.inspect`（JSON + Mermaid `stateDiagram-v2`）与编辑器只读实时拓扑监视器。
> 2. **基础前向 PBR、主方向光阴影与贴图采样（`RENDER-01`）**：克制边界，不做延迟渲染、多级联 CSM 或后处理栈；新增纯托管可选包 `Packages/Rendering`（`Cascaded.Rendering.dll`，2D 工程 `PKG-03` 零载荷），提供 `[AssetType]` `PbrMaterial`（`.mat`，严守 `ASSET-06` 不入清单禁令、原生参与 `PKG-02` 闭包裁剪）、`DirectionalLight` / `PbrMaterialBinding` 组件与单 `frame.Graph` 两 Pass 前向渲染器（Pass 1 `2048×2048` 主方向光阴影深度图 → Pass 2 Cook-Torrance GGX + BaseColor/Normal/MetallicRoughness 贴图采样与 `1×1` 兜底纹理 + 3×3 PCF 软阴影），Vulkan & D3D12 双后端像素一致、稳态 `extraSubmits=0`/`structAllocs=0`。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| ANIM-03 | [`2027-01-01-add-code-first-anim-pipeline-and-readonly-graph`](../openspec/changes/archive/2027-01-01-add-code-first-anim-pipeline-and-readonly-graph/evidence/verification.md) | 已归档（2027-01-01） | 强类型声明式 C# `AnimStateMachine<TState>`（自动条件表达式捕获、优先级防自打断、`AnimTrigger` 自动清零、`ValidateTopology()`）；`BlendSpace1D`（重复同名 SyncMarker 区间序数对齐 + 跨 Marker/跨循环单调事件展开 + 主权重过滤）、`AvatarMask` Override/Additive、`AnimMontage`（`[AssetType]` `.montage` + `RateScale`/段级剪辑 + `PKG-02` `.scene → .montage → .anim → .skel` 裁剪）/`MontageSlot`、`AnimNotifyState` 打断必 `End`、`Inertializer`（`-2.5*x/v` 严格无过冲五次多项式、热路径 0 B 分配）与 `TwoBoneIK`/`LookAt` 解析真值；`anim.inspect`（JSON + 多实体唯一全局 ID Mermaid）与编辑器只读实时拓扑监视器（`EditorWeb/anim-graph.html` 活跃边实时高亮），双配置构建/封装/GPU 蒙皮/双门禁/双复审全绿（零绑定锁变更）。 |
| RENDER-01 | [`2027-01-01-add-basic-forward-pbr-lighting-and-shadows`](../openspec/changes/archive/2027-01-01-add-basic-forward-pbr-lighting-and-shadows/evidence/verification.md) | 已归档（2027-01-01） | 可选包 `Packages/Rendering`（`Cascaded.Rendering.dll`，2D 零载荷、`PKG-02` `.scene → .mat → .tex` 传递裁剪、`.mat` 不入 `AssetArtifacts.json`、单根无自冲突与双根同 GUID 严格拒绝）；`PbrMaterial`/`DirectionalLight`/`PbrMaterialBinding` 序列化与 `AssetDatabase` 公开解析链；单 `frame.Graph` 主方向光阴影 Pass + 前向 Cook-Torrance PBR Pass（BaseColor/Normal/MetallicRoughness 采样 + `1×1` `E_R32_SFLOAT` 兜底 + `DoubleSided` 背面剔除与 `SV_IsFrontFace` 法线翻转 + 3×3 PCF 与 3 流 AlphaTest 阴影裁剪），Vulkan/D3D12 双配置像素完全对齐（7/7 全项含法线/金属粗糙度/镂空阴影）、`extraSubmits=0`/`structAllocs=0`、Debug Validation Layer 0 报错、双复审全绿（零绑定锁变更）。 |

#### 已归档（批次 J：蒙皮接入 Forward PBR 与内嵌动画拓扑 + 第三人称动作垂直切片 + 历史工具清账）

> **背景与架构裁定（2027-01-01）**：
> 承接批次 I（`ANIM-03` + `RENDER-01`），暂缓需物理手柄验证的 `INPUT-01`，按「渲染蒙皮闭环 + 消除外部浏览器弹窗 + 真实 3D 动作垂直切片 + 工具清账」四线并行推进（全程零 C++ `CA_BIND()` 绑定锁变更）：
> 1. **蒙皮接入 Forward PBR + 主方向光动态阴影 + 编辑器内嵌只读 `anim-graph.html`（`RENDER-02`）**：在 `Packages/Rendering` 零静态依赖 `Packages/Animation` 的前提下新增纯数据 `ForwardPbrSkinnedDraw`/`CollectSkinnedDraws` 契约与共享 `PbrCommon.hslang` 的 `ForwardPbrSkinned.slang` / `ShadowDepthSkinned.slang`，让静态与蒙皮网格在同一 `frame.Graph` 统一投射/接收主方向光阴影并保持稳态 `extraSubmits=0`/`structAllocs=0`；彻底删除 `ImGuiEditorShell` 中外部浏览器 `Process.Start(UseShellExecute = true)`，复用单实例 `ICefPanel::Navigate` 在编辑器停靠面板内嵌切换 `assets.html ↔ anim-graph.html` 并补齐 `/anim-graph.html` 缺失 `503` 诊断页。
> 2. **第三人称动作垂直切片样板（`GAME-01`）**：新增独立样板 `Samples/ActionVerticalSlice3D/`（零扰动 `PhysicsSandbox3D`），串联 `Jolt` 角色控制、`ANIM-03`（`AnimStateMachine`、`BlendSpace1D`+`SyncMarker`、攻击/闪避 `AnimMontage`+`AnimNotifyState` 必 `End`、`Inertializer`、斜坡 `TwoBoneIK`、`AnimDebugRegistry`）、`RENDER-02`（静/蒙皮 PBR + 动态阴影）、`Audio` 与同图 `RuntimeUI` HUD，并经 `Tools/check_action_vertical_slice.py` 走完「编辑器联调 → `PKG-02`/`PKG-03` 仓外裁剪导出 → 双后端 `CascadedPlayer.exe` 后台实玩」全链路验收。
> 3. **工具链与测试器遗留小账清零（`HYGIENE-01`）**：一次性清理 `docs/backlog.md` 剩余全部 4+1 条仓内待修项（扩展 `check_hash_sources.py` 扫描容器元素/`hasher.hash(obj.member)`/宏与别名并通过 `vk::PushConstantRange` 真实负控、删除零调用点死代码 `PipelineStatesObject.{h,cpp}` 清空 `hash_source_exceptions.txt`、清理 `.claude/workflows/scripts/` 15 个悬空脚本与 1 处失效 glob 提示、嵌入 UTF-8 清单修复 `GPUBackendTester` 交互写图与中文路径 `--report`）。`HYGIENE-01` 与 `RENDER-02` 文件面 100% 正交可并行。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| HYGIENE-01 | [`2027-01-01-clear-tooling-and-tester-backlog`](../openspec/changes/archive/2027-01-01-clear-tooling-and-tester-backlog/evidence/verification.md) | 已归档（2027-01-01） | `check_hash_sources.py` 平衡 `<...>` 覆盖容器元素/多参 `hasher.hash(obj.member)`/宏与别名/字符串字面量剥离并通过 `vk::PushConstantRange` 真实负控；删除死代码 `PipelineStatesObject.{h,cpp}` 清空 `hash_source_exceptions.txt`（0 例外）；清理 `.claude/workflows/scripts/` 15 个悬空脚本与 1 处失效 glob（0 缺失）；嵌入 `CascadedUtf8.manifest` 修复 `GPUBackendTester` 交互写图与中文 `--report` 落盘；`docs/backlog.md` 仓内待修项清零。 |
| RENDER-02 | [`2027-01-01-add-skinned-forward-pbr-and-editor-preview`](../openspec/changes/archive/2027-01-01-add-skinned-forward-pbr-and-editor-preview/evidence/verification.md) | 已归档（2027-01-01） | `Packages/Rendering` 零耦合 `ForwardPbrSkinnedDraw`/`CollectSkinnedDraws`、单图蒙皮 PBR + 动态阴影（Opaque/AlphaTest/Normal/MR/DoubleSided/带符号 `PbrCofactor3x3`/零权重无蒙皮兜底/2× 扩容、稳态 `extraSubmits=0`/`structAllocs=0`、Vulkan/D3D12 像素差异 `0.00`）；删除外部浏览器 `Process.Start`，单实例 `ICefPanel` 内嵌切换 `assets.html ↔ anim-graph.html` + `PROTOCOL.md`/`protocol.ts` 三端镜像 + `/anim-graph.html` `503` 诊断页 + 双配置双门禁（含真前台桌面 `--interactive --input-mode foreground` 双后端 14/14）与双独立复审全绿（零绑定锁变更）。 |
| GAME-01 | [`2027-01-01-add-third-person-action-vertical-slice`](../openspec/changes/archive/2027-01-01-add-third-person-action-vertical-slice/evidence/verification.md) | 已归档（2027-01-01） | 独立样板 `Samples/ActionVerticalSlice3D/`（零扰动 `PhysicsSandbox3D`），真实集成 `Jolt` + `ANIM-03`（`Idle`/`Jump`/`Walk`/`Run`/`AttackLight`/`Dodge` 全剪辑驱动、连续相位 `BlendSpace1D`、攻击被打断必 `End`、20° 斜坡 `TwoBoneIK` `ikErr=0.00000`）+ `RENDER-02` + `Audio` + `RuntimeUI`；`Tools/check_action_vertical_slice.py` 双配置完成资产校验（28/28）、编辑器 PBR/内嵌拓扑联调、`PKG-02`/`PKG-03` 仓外裁剪导出（剔除 3 项冗余，保留 40 项）与 Vulkan/D3D12 独立播放器后台实玩及全量既有门禁+真前台桌面门禁+双复审全绿（零绑定锁变更）。 |

#### 已归档（批次 K：前向多光源与 HDR/IBL + 编辑器 3D 调试线框与 PBR 模板 + 声明式键鼠输入重绑定）

> **背景与架构裁定（2027-01-02）**：
> 承接批次 J（`RENDER-02` + `GAME-01` + `HYGIENE-01`），按「画面质感跃升 + 编辑器创作体验 + 玩法输入解耦」三线并行推进（全程零 C++ `CA_BIND()` 绑定锁变更，继续暂缓需物理手柄硬件的 `INPUT-01b`）：
> 1. **前向多光源 + 程序化天空/解析 IBL + 单图 HDR/ACES/Bloom 后处理（`RENDER-03`）**：在 `Packages/Rendering` 新增 `PointLight`/`SpotLight`/`EnvironmentLighting` 场景组件与 32 盏局部光结构化缓冲，复用双后端既有 `E_R16G16B16A16_SFLOAT` 实现单图 HDR 渲染、程序化天空与解析金属环境反射、曝光与可选半分辨率 Bloom，稳态保持 `extraSubmits=0 / structAllocs=0`，并升级 `ActionVerticalSlice3D` 接入展示。
> 2. **键鼠声明式 `InputAction` 映射与运行期重绑定（`INPUT-01a`）**：在 `Scripting.Managed` 新增纯托管 `InputAction`/`InputActionMap`（支持单键/鼠标/修饰键/1D&2D 组合轴、JSON schema v1 原子保存与损坏回退、按住改键 `waitForRelease` 防幽灵触发及预留 `IGamepadInputProvider`），100% 兼容既有 `PlayerInputSnapshot`，并将 `ActionVerticalSlice3D` 迁至声明式映射；与 `RENDER-03` 文件面正交可并行实施（Wave 1）。
> 3. **编辑器 3D 调试线框（`DebugDraw3D`）与开箱即用 PBR 3D 模板升级（`ED-12`）**：在 `Scripting.Managed` 定义零耦合 `DebugDraw3D` 收集契约，在 `Packages/Rendering` 基于双后端既有 `ETopology::eLineList` 落地同图 `DebugLineRenderer`（网格/灯光/相机/骨骼/碰撞体），在编辑器接入 SceneView 开关/偏好/`editor.debug_draw` RPC，并将 `Templates/3D` 升级为开箱自带 `Math3D + Rendering` PBR/阴影/天空/调试网格的 3D 模板（Wave 2，承接 `RENDER-03`）。

| 编号 | OpenSpec change | 前置 | 完成后能验证什么 |
| --- | --- | --- | --- |
| RENDER-03 | [`2027-01-02-add-forward-multilight-ibl-and-hdr-post`](../openspec/changes/archive/2027-01-02-add-forward-multilight-ibl-and-hdr-post/evidence/verification.md) | 已归档（2027-01-02） | `PointLight`/`SpotLight`/`EnvironmentLighting` 组件与 32 盏局部光统一静/蒙皮 PBR 求值（世界层级解算）、程序化天空与金属解析 IBL、单图 `RGBA16F` HDR + 曝光/ACES/可选 Bloom（`BloomIntensity=0` 旁路并保留旧清屏与 `ClearColorTarget=false` 严格 `discard` 语义）、D3D12 `DepthWriteMask` 映射对齐 Vulkan；`check_forward_pbr.py` 12/12（双配置双后端像素差异 `0.00`、`extraSubmits=0`/`structAllocs=0`、Debug 验证层 0 报错）、`ActionVerticalSlice3D` 升级及双独立复审全绿（零绑定锁变更）。 |
| INPUT-01a | [`2027-01-02-add-input-action-map-and-rebinding`](../openspec/changes/archive/2027-01-02-add-input-action-map-and-rebinding/evidence/verification.md) | 已归档（2027-01-02） | `InputAction`/`InputActionMap`（键鼠多绑定 OR、修饰键、1D/2D 归一化组合轴含 `Gamepad`、原子 JSON 持久化与损坏/缺字段回退、预留 `IGamepadInputProvider`）、运行期改键绑定级 `waitForRelease` 防误触发（含共享已按住物理键 `J→W`、聚焦恢复与直接 `RouteTo(A→B)` 切换及离屏多帧保留）、`update.Input` 100% 兼容及 `ActionVerticalSlice3D` 迁移；`InputActionMapTests`、全量既有门禁、真前台桌面门禁与双独立复审全绿（零绑定锁变更）。 |
| ED-12 | [`2027-01-02-add-editor-debug-draw-and-pbr-3d-template`](../openspec/changes/archive/2027-01-02-add-editor-debug-draw-and-pbr-3d-template/evidence/verification.md) | 已归档（2027-01-02） | `Scripting.Managed` 纯数据 `DebugDraw3D`（9 图元/65536 上限/0 B 稳态 GC）+ `Packages/Rendering` 双后端 `eLineList` 同图 `DebugLineRenderer` + 编辑器 SceneView 工具栏 `[线框:开/关]` / 视图菜单 / `EditorPreferences` / `editor.debug_draw` RPC + `ActionVerticalSlice3D` 骨骼/真实斜坡 IK/胶囊可视化；`Templates/3D` 升级为开箱即用 PBR 3D 模板（`Math3D + Rendering`、非覆盖着色器补齐、`MainCamera` 驱动、2D 模板仍零载荷纯度）并通过 `check_external_project.py`（10/10）、编辑器双门禁（含真前台桌面 `--interactive --input-mode foreground` 双后端）与双独立复审全绿（零绑定锁变更）。 |

#### 后续候选 change

下表为排期建议，尚未创建 OpenSpec 工件。前置列标明可以并行的部分。

| 方向 | 编号与候选名 | 前置 | 预期结果 |
| --- | --- | --- | --- |
| 物理手柄接入 | INPUT-01b（待立项） | INPUT-01a | 基于 `IGamepadInputProvider` 接入 XInput/Gamepad 物理手柄模拟轴、热插拔与断连回零真机验收。 |
| 现代模型格式扩展与光追加速 | RT-01 / FBX-01（待立项） | ANIM-01、ANIM-02 | 按需接入新格式前端（如 `.fbx` 实现 `IModelFormatParser` 零后端重复），以及在 Vulkan/D3D12 后端消费 `CAMH` 分离位置流与 Submesh 标志构建本机硬件光追 BLAS/TLAS。 |

**优先跑通试玩。** 资源身份和 Prefab 依次推进，这条线可与物理和角色控制并行，首个手工摆放的关卡无需等待两者。沙盒可玩后，按内容需要分别立项骨骼与动画采样、蒙皮接入、空间音频和运行时 UI。蒙皮与图形开发线共同核对接口。阶段 7 用同一工程验证独立发布。

#### 已有运行时基础

1. **托管游戏模块已归档（2026-12-12）。** 工程按脚本版本登记能力，按游戏会话创建实例。跨包依赖、停止试玩、重载失败回退和旧版本释放已在编辑器验证。[接入示例](game-modules.md) · [验收记录](../openspec/changes/archive/2026-12-12-add-managed-game-modules/evidence/verification.md)
2. **可选 ECS 原型已归档（2026-12-12）。** 独立玩法包提供速度和移动系统，按 UUID 将位置投影到试玩副本。简单移动默认用串行批量查询。T7b 已实现完整查询批量校验和写回，T7c 可指定参与投影的实体，默认移动仍为串行。[验收与基准](../openspec/changes/archive/2026-12-12-add-managed-ecs-prototype/evidence/verification.md)
3. **可选 Jolt 包已归档（2026-12-12）。** C# 工程可创建物理世界并推进盒子模拟。原生模块通过 C ABI 使用引擎 worker，已验证共享池并行、试玩清理与脚本版本回收。[验收记录](../openspec/changes/archive/2026-12-12-add-optional-jolt-physics/evidence/verification.md)

### 近期进展（2026-12-12）

当前处于阶段 5 和 6 的交汇点。批量文件 I/O、C# 渲染宿主和游戏脚本均已使用原生任务系统。PNG/OBJ 导入和场景存取已具备，C# 结构化资源已通过生成读写代码完成磁盘往返。运行时已能按持久资源引用绘制导入网格。日常 GPU 回归已切换到静默入口。编辑器支持编辑和保存场景，游戏与 SceneView 共用基础不透明绘制管线。

空图与回调诊断两批修复均已通过验收，于 2026-12-06 归档。常规双后端回归现在默认限定帧数、运行时间和日志量。[空图验收](../openspec/changes/archive/2026-12-06-fix-empty-gpu-graph/evidence/results.md) · [回调和回归入口验收](../openspec/changes/archive/2026-12-06-harden-regression-diagnostics/evidence/results.md)

原生任务调度修复已于 2026-12-06 归档。专用队列唤醒、主线程归属、帧事件和跨批等待均已通过 CPU 回归，Debug 连续 12 轮共 132 次通过。[调度规范](../openspec/specs/native-task-scheduling/spec.md) · [验收记录](../openspec/changes/archive/2026-12-06-fix-task-scheduler-correctness/evidence/results.md)

引擎的资源、组件、场景与脚本接口均按数据依赖和访问权限组织并发。执行任务的线程可由调度器选择；需要排序的操作只在它们共享的数据上协调。

1. **异步资源加载原型已验证。** `ThreadManager` 和 NVIDIA `stdexec` 在同一组引擎 worker 上各通过 12 轮 CAMH 加载、跨线程消费和场景关闭验收。当前这条资源链建议沿用 `ThreadManager`，T6b、T10 与 T10b 已对照依赖汇合与驻留情况，尚未切换默认加载策略。帧内短任务仍单独用分块 `ParallelFor` 比较帧耗时。[选型与复跑记录](../openspec/changes/archive/2026-12-06-prototype-async-resource-loading/evidence/results.md)
2. **C# 场景脚本任务接口已通过验收。** 脚本通过 `scene.Tasks` 提交计算、分块并行处理数据、组合依赖，并按需选择串行执行器。调用方能取得结果、异常或取消状态。场景关闭时取消所属任务，待运行中的托管回调结束后释放其引用。

   真实玩法脚本在四个引擎 worker 上分块计算，按实体 ID 核对的结果与串行计算一致。渲染脚本切换可见实例后，Vulkan 和 D3D12 均读回了预期像素。计算失败和旧场景关闭后的写入次数均为零。[任务接口规范](../openspec/specs/scoped-script-tasks/spec.md) · [验收与复跑记录](../openspec/changes/archive/2026-12-06-add-scoped-script-tasks/evidence/results.md)

3. **C# 结构化资源的编译期序列化已通过验收。** 游戏程序集中的模型显示配置由 Roslyn 生成强类型读写、工厂和登记代码；改名后可读旧文件，字段不支持时在构建阶段定位。Vulkan 和 D3D12 均验证了实际落盘、损坏文件保留旧资源，以及 CATX/CAMH 历史字节兼容。[验收与复跑记录](../openspec/changes/archive/2026-12-06-generate-csharp-asset-codecs/evidence/results.md)
4. **双后端日常 GPU 回归已通过静默验收。** 原生绘制与 C# 场景网格均可离屏读回，窗口呈现和交互验证走显式桌面入口。三角形、纹理与材质示例已收录在 [C# 渲染示例](design.html#render-gallery)，离屏回归通过，交互窗口仍需人工观察。[回归入口与复跑方法](testing.md)
5. **让一个真实对象走完场景编辑流程（已归档）。** 游戏和编辑器可以从同一个 SceneAsset 创建独立场景实例。CEF 资产浏览器支持打开场景和放入已导入的 OBJ，Inspector 可按实体 UUID 编辑 Position 并保存。Vulkan 和 D3D12 均已验证两个同名实体的独立移动、保存失败重试及关闭重开后的画面。[编辑器场景验收](../openspec/changes/archive/2026-12-07-edit-scene-meshes-in-editor/evidence/verification.md) · [运行时网格验收](../openspec/changes/archive/2026-12-07-render-referenced-scene-meshes/evidence/results.md)
6. **基础 3D 绘制与相机已迁入 Mesh3D 示例。** C# 游戏按实体 UUID 选取透视相机，SceneView 独立绕转、平移和缩放。两者复用局部网格与不透明绘制路径，支持完整模型变换及跨着色器的深度遮挡。[相机验收](../openspec/changes/archive/2026-12-07-add-scene-camera-rendering/evidence/verification.md)
7. **统一窗口输入与编辑器文本输入（已归档）。** 编辑器的中文资产搜索、视口拖拽和玩法焦点隔离已验收。玩法通过游戏会话的更新上下文读取动作。设备来源、玩家分配和接收目标分别表达；跨场景持有、失焦释放及无窗口来源均已验收。后续接手柄时验证模拟轴与断连，接触屏时验证多指独立捕获。[输入验收](../openspec/changes/archive/2026-12-08-route-window-input/evidence/README.md) · [设备接入设计](../openspec/changes/archive/2026-12-08-route-window-input/design.md)
8. **在编辑器里试玩当前场景（已归档）。** 点击 Inspector 的“运行”即可用当前编辑文档的内存副本在游戏窗口验证相机与玩法输入，包含尚未保存的修改。点击“停止”或关闭游戏窗后回到原文档继续编辑。Vulkan 与 D3D12 均已验收。[试玩验收](../openspec/changes/archive/2026-12-09-play-current-editor-scene/evidence/verification.md)
9. **在编辑器内重新编译游戏脚本（已归档）。** 保存 C# 源码后可在 Console 查看编译结果。试玩期间继续使用当前版本，停止后下一轮启用新版。生成的资源读写代码随版本切换，已加载资源保留兼容的未保存字段。[脚本重载验收](../openspec/changes/archive/2026-12-11-reload-game-scripts-in-editor/evidence/verification.md)
10. **拆分编辑器和工程 ShaderLibrary（已归档）。** Vulkan 与 D3D12 按库查找程序、参数布局和管线，工程 shader 出错时 ImGui 仍能显示诊断。随后另立 change 实现工程 shader 保存后的后台编译与版本切换。[多库挂载规范](../openspec/specs/shader-library-mounts/spec.md) · [验收记录](../openspec/changes/archive/2026-12-11-mount-multiple-shader-libraries/verification.md)
11. **工程自有绘制管线（已归档）。** 工程可以分别登记 SceneView 与游戏视口的 C# 绘制入口，空工程可直接编辑和运行。纯 2D 与网格 3D 示例具有独立的源码及 shader 根，绘制注册随脚本热重载切换。[工程绘制接口与示例](project-rendering.md) · [验收记录](../openspec/changes/archive/2026-12-12-project-owned-render-pipelines/evidence/verification.md)

手柄、重绑定、编辑器分组、实体脚本挂载和材质按实际内容安排。完整 ECS、更多导入格式、缩略图与运行中玩法状态迁移后置。

若能稳定复现编辑器正常退出后 CEF 子进程仍锁住产物并阻断构建，优先修复这个构建阻塞。[构建记录](../openspec/changes/archive/2026-12-06-editor-agent-control/evidence/3.5-final-build.txt)

---

## 四、指针（本文件不复制内容）

| 想知道什么 | 去哪 |
|---|---|
| 某条要求算不算数 | `openspec/specs/<能力>/spec.md` |
| 某个改动做到哪了 | `openspec/changes/<change>/tasks.md` |
| 还欠什么 | `docs/backlog.md` |
| 后端还差什么 | `docs/vulkan-backend-alignment.md` |
| 有哪些模块 | `docs/architecture.md` |
| 试过并失败的做法 | `docs/failed-approaches.md` |

---

## 五、维护

**什么时候必须改这份文件**：产品目标或后续阶段方向变化时；一个 change 归档时；某个阶段从「进行中」变成「已完成」时；后续阶段立项时。

**如何复核进度**

在仓库中运行 `python -B Tools/check_roadmap.py`。工具只读检查下列记录，任一不满足即报告行号并非零退出。

1. 正文中 `openspec/changes/<路径>` 与 `docs/<文件>.md` 这两类反引号路径应存在于仓库内。跳过带尖括号的模板和围栏代码块。
2. 「阶段 2」表中的日期和 change 名应对应 `openspec/changes/archive/` 下的完整目录名。
3. 「阶段 3」表里每行「状态」写的分数与对应 `tasks.md` 的实际勾选数一致。

4. 按日期记录的工作顺序表里，标为“已归档”的 change 必须有当天的归档和全部打勾的任务。计划中的条目可以尚未创建。

用 `python -B Tools/test_check_roadmap.py` 在隔离目录运行正反例。
