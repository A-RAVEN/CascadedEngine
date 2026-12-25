# GM-06A 执行记录

基线 a1e1330d。北京时间 2026-12-25 16:15 开始，A 截止 18:00，B 截止 21:00，C 含批次复审截止 12-26 01:00。仅使用当前 PC，无登录。保留工作区原有 3D 改动。

场景独审发现基址零掩盖漏加和双加、原始局部写不能要求整步长，且任务 1.1 空泛。判据独审指出 GM-02A 合计和视图重建都不能证明物理历史隔离，旧同址夹具直接访问空对象，FirstElement 不能按 UINT 缩窄。核查现有代码及工具入口后全部采纳，修订 tasks 和 design 验收矩阵 v2。将统计、同址构造、视图、地址和值例的证据分开。

两名原审查者复核 v2 均通过。openspec validate separate-d3d12-buffer-storage --strict --no-interactive 通过。固定此版，Ordinary 的非法写保持 Failed/Recording。

入口清单　RenderBackend_D3D12::CreateGPUBuffer 创建并登记所有权，CreateShaderBuffer 附加版本；ReserveShaderUpload 和原始 Graph 上传汇合到 m_BufferDataUploads。图内临时资源由 D3D12GraphLocalResourceManager 单独分配。执行器收集 GraphAccess、取得初态、执行后发布末态和历史，执行槽保留外部对象。CopyBufferView 委托逻辑对象，缓存随对象释放并持有描述符分配器。Readback 有 Map 与 CopyBufferRegion 两条读取路径。设备初始化分配 m_GraphGeneration，原地重建探针必须跟随存储拆分。

首次 a-base 编译期间已切换构造函数，旧 TestGraphResourceReuse 未适配而报 C2672，故这次中间构建没有用作正式对照。改为在原址构造含真实独占资源的对象，保留原依赖和失效代际断言，并另用两个正式 CreateGPUBuffer 对象验证隔离。生产地址计算以 BufferRange::Resolve 为入口，视图经 FirstElement 填充。复制使用独立的 range.offset 作为源。直接 Map 只移动 CPU 读取起点，GPU 复制只移动源区间，两个恢复屏障仍覆盖整资源。普通及 typed 上传复用相同记录循环，typed 前端版本检查没有改动。

a-test 重新编译通过。a-views 验证 cycles、failure、rebuild。a-persistent 验证两种布局各 detail、time、verify，冷持有对应 1000 和 1 个分配，请求均为 80000 字节。三轮单改、间隔改、全改、释放和补回均由夹具逐字验证，最后排空。a-regression 的三项测试在统计开关两种状态下均通过，a-gs1 验证队列四段、执行槽退休、切分屏障和图内前向别名。双后端套件的 Vulkan 项只作为回归。

a-gs2/d3d12-life/sync.trace 在 g=0 记录 buffer_ranges 的 bounds/product/descriptors 和 buffer_storage 的 separate/isolated/fresh 全为 1，保留 lifetime_reuse 原有证据。未改变 RenderInterface、Vulkan、图内别名分配、队列等待及状态发布时机。这里只验证独占 GPU 和生产函数非零值例，未运行 CPU 可见堆读回、真实共享以及 Debug 专属分支。

交付复审核对了独占身份、范围、视图和 GS-02，提醒同一 CRenderBackend 若原地反初始化再初始化，通用所有权不能单独判定物理代际。核查现有模块和重建夹具均新建实例，复审者确认现行契约无阻断。直接读回已比对设备代际，下一步物理归并入口同时检查提交代际。GS-02 双后端 36 例及全部探针套件离线复算已通过。

a-off 恢复 CA_SHADER_LIFETIME_PROBES=OFF，a-build 执行 build.bat --offline-fetch --with-tracy --no-configure --render-fixtures，退出 0，BUILD SUCCESSFUL。a-normal 普通配置的两后端四段和退休通过。evidence/manifest.json 保存实际命令、条数与 SHA-256，commands.zip 含各次退出码和日志。将同目录的 zip 展开到同一空目录，替换清单中 -offline 命令的 out/gm6 为展开目录，可复算。已逐文件核对并从新展开的证据复算全部六组，网页 15 个链接检查通过。

独立交付复审补核普通构建、四份报告、三个二进制哈希和七包 535 项原件后支持归档。同步 d3d12-buffer-storage 的物理所有权及逻辑范围两项要求。
