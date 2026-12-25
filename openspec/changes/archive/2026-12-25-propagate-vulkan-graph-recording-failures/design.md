## Context

**RA-03 · P0 · Vulkan 录制失败传播与状态发布**

### B01 Vulkan 同步图可能漏画但报告成功（路径可达）

创建帧缓冲异常被转成空值，录制函数直接返回。若同图其他工作成功提交，存在漏掉渲染后仍发布状态的路径。延迟路径不同。

原始依据及定位　VulkanRenderBackendNew/private/RenderBackend_Vulkan.cpp 2009–2020、GPUGraph/VulkanGraphExecutor.cpp 925–961、2768–2781

## Goals / Non-Goals

- 让必须录制的帧缓冲创建失败通过图执行器传给调用方。
- 用真实提交边界控制完成证明、状态发布、失败清理和后续重试。
- 范围外包括重写调度器、取消合法空图、把延迟路径直接判为已损坏。

## Decisions

沿帧缓冲创建、同步渲染阶段录制、批次提交与状态发布传递有上下文的失败。区分合法无工作与必须生成的命令缺失。

在现有执行器中停止依赖失败阶段的提交。丢弃未提交的推测末态，仅为实际已提交前缀保留完成证据和保活。延迟路径独立复核，不能用笼统的整图回滚覆盖已提交工作。

## 面向测试用例编程专项审查

本次为设计阶段静态审查。上文记录原条件和发现，以下逐类核查拟议改法与可能误放行的反例。原审计登记为工程问题。以下检查不预设存在操纵。

- **Hardcoding（硬编码）**　按阶段是否需要帧缓冲判断，不能匹配某个图名或尺寸。
- **Test Overfitting（测试过拟合）**　改变失败位置并加入独立传输工作，失败仍须可见。
- **Teaching to the Test（应试式开发）**　只在创建边界注入失败，实际录制器与提交路径负责传播。
- **Benchmark Gaming（跑分作弊）**　未录制绘制的短帧没有可比性，保留失败阶段与提交量。
- **Specification Gaming（规格投机）**　合法空图、只传输图仍应成功，失败前缀契约不变。
- **Reward Hacking（奖励黑客）**　对照返回值、后端提交记录和已发布状态，防止提交其他批次后整图假成功。

**结论**　防止漏画后报告成功。上述反例用于判别方案是否兑现原要求。本轮未执行实现验证，B01 保持开放。实施前核对初版、现行契约和修订差异，若范围或判据变化须先复审。验收前另存本项实现专项审计，不能沿用设计结论。

## Risks / Trade-offs

错误分支可能遗留录制对象。用已有执行槽清理，重试时以已发布状态为起点，禁止额外 WaitIdle 掩盖问题。

## Migration Plan

同步迁移 VulkanRenderBackendNew 的帧缓冲所有者、VulkanGraphExecutor 与图提交回归。回退时成组恢复相容的产物和调用方，保留失败证据，并撤回受影响结论。

## 开工修订 v2 与实际验收材料

基线 71422eb9。原“后段”指已录制过一次真实绘制后再失败。Execute 先在循环内录完各批次，再进入 SubmitBatches。首段和后段帧缓冲失败均处在首次提交前。不能把已录制当成已提交，不能改提交顺序来制造 Partial。

1. 入口用 ExecuteGraphTracked 强制同步，另以 ExecuteGraphDeferred 核对实际 deferred 与完成点。执行器在必要光栅工作缺少 RenderPass、附件视图、Framebuffer 或实际 Draw 所需 pipeline 时终止并保留 Recording、阶段号和原因。BuildPipelineStates 获取 RenderPass 失败不得继续重试后静默漏画。无绘制的清屏仍然需要附件、RenderPass 和帧缓冲。空图、纯传输、合法无工作阶段、仅 finalize 保持原语义。不改变 compute 路由与调度。DeviceLost 优先。
2. 调用方读取已有 GraphSubmissionResult，明确阶段和底层原因放在执行器日志与探针轨迹。失败禁止进入 SubmitBatches、ApplyExternalResourceStates、依赖 Publish 与 Present。不能仅置错误而继续。按现有 FinishRecording、Release、延迟退休及隔离边界处理所有者。同步缓存命中保留，创建失败不插入空项。未提交失败图新增的缓存项可由后端按身份撤销，已获得交换链图像或真实提交的隔离不得被恢复逻辑清空。延迟帧缓冲随原执行器释放。不得额外 WaitIdle。交换链已获取后的失败以隔离代码核对，恢复场景用本机离屏图。
3. GPUBackendTester 探针版新隔离入口，限定 GS 轨迹已开启，后端私有单次注入只作用于第 N 次真正的帧缓冲创建，位于缓存 miss 后设备调用边界，抛出非 DeviceLost 的 vk::SystemError。测试不读取私有对象。先保留旧版首个同步反例，再修传播。独立进程交叉运行同步/延迟、第一次/第二次创建失败，两个不同尺寸的外部颜色目标、顶点上传依赖和独立缓冲写。每案先空图和纯传输初始化全量哨兵，失败图先有实际传输录制，两个目标各画三角形。用缓存 miss 序号和原生事件判实录顺序，第二次失败前必须已有 draw。以返回值、阶段日志和真实轨迹相互印证。Failed/Recording，零提交、三掩码、点值、呈现、队列信号和状态发布，允许录制未提交命令。用弱引用证明未提交对象释放。状态发布在读回前判定，再核对缓冲与目标哨兵未变。同后端同资源解除故障重试，实绘中心红色和边角清屏色不同于原哨兵，独立写入生效。延迟成功必须有真实点并等到完成。保留实际缓存命中及清屏无 Draw 对照。
4. 真实已提交前缀另以现有 Vulkan TestShaderPartial 同步与延迟独立进程验证，检查 Partial/Submit、Direct 已接受点、未提交尾部无点、快照及分配保活、完成后隔离与安全关停，不给失败整图发布推测末态。当前 PC 上 GS-01 已观察两条独立队列。复跑 TestEmptyGPUGraph、TestImageUploadFailure、TestDeferredGraphTransfers 与普通构建回归。区分故障注入、真实命令提交与未模拟的驱动丢失。
5. 误放行反例包括预检拒绝冒充 Recording、仅输出相同哨兵、未命中注入、只核对错误而漏掉提交或末态、声明延迟却走同步。核对 GS begin/end、创建尝试、draw、submit/list/signal、显式末态应用事件及 publish。破坏命中、伪状态发布或提交、破坏恢复证据均应被拒绝。保留原始内外退出、构建配置、离线复算及首个失败日志。

### v2.1 空图回归运行条件

首轮独立回归 reg/TestEmptyGPUGraph.json 记录 window-show，停止后核对到 NewWindow 默认可见且聚焦。仅将该用例两个真实窗口改为 visible=false、focused=false，保留原始 surface、呈现、捕获、后续所有断言及外层可见窗口拦截。复跑同一命令并额外覆盖共享用例 D3D12。不得隐藏错误窗口、过滤事件或换离屏图跳过交换链。六类专项复核仍以生产入口完整工作量与真实报告为准。
