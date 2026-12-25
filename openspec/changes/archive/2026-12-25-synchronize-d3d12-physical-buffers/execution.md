# GM-06B 执行记录

北京时间 2026-12-25 16:33 开始，截止 21:00。基线 784d16c7，GM-06A 与 GM-07B 已归档。当前 PC，无登录。

场景审查与判据审查均指出 Draw 只有 Batch 覆盖 Pass，逐次 IA 和 Dispatch 覆盖另算。单看 Pass 汇总、合并后的代表保活、同堆号或最终内容都会漏判。核查生产反射、参数冻结和工具入口后采纳两方意见，修订 tasks 和 design 验收矩阵 v2。补足原传输用例缺的同图部分覆盖，分离初次状态交接与兼容读、独立提交与合并提交、失败前缀的退休凭据和发布。GS-03 已包含原两组专项，上传故障用 D3D12 八例。

两位前审均已复核通过 v2，OpenSpec strict 通过，14 项待执行。首轮双读采用上传后同图共同获取，再由下一图覆写。D3D12 单队列映射仅由生产函数值例覆盖，GS-02 的折叠模式属于 Vulkan。核查实现中批次间由帧局部 Fence 排序，图尾时间线与 RetainBuffer 的槽证明分离。失败返回发生在 ApplyExternalResourceStates 和 PublishExternalAccess 之前，部分提交被后端故障状态隔离，直接读回已使用物理记录。

实施要点　先取得实际 ShaderResourceSet 和反射 IA，再在合并前检查每命令绑定。Plan 以物理序号取得本图代表，逐逻辑代际 RetainBuffer；临时对象放置后复查。PassRWState 用汇总做依赖，用有序边展开 ResourceUsageRangeData。同一批次内重复使用由 PrepareBatchResourceBarriers 预填 GPUExecutionBatch.commandBarriers，在精确消费点用 ExecuteBarriers，必要时按原始首尾操作保留渲染附件。跨批仍用原拆分、局部 Fence 和批次队列，跨图仍由 GPUResourceAccess 在真实成功后发布一次。

首轮 b-first 在新值例定义尚未落盘时链接失败，b-next 补全后构建成功。b-raw 真共页冲突零提交且结果正确，发现覆写前同一 Compute 点重复等待，已在提交范围中按各自实际队列压缩，并把较晚使用的释放依赖从图首移到消费前一批的释放段。b-handoff 验证两次等同一点变一次。该次另把首次转场当成普通读，b-gs2 在 prepare before C 失败。核对 GS-02 旧契约，转场必须先于异队列依赖其结果的读取。恢复原 writeOrTransition 语义并保留全部断言，后续重采。

b-fix-gs2 恢复转场依赖后 36 项通过。首次 b-gs3 在旧专项 texture 出现 ACCESS_VIOLATION。复核发现提前创建 PSO 会经 GetTextureResourceInfo 访问尚未放置的内部纹理，AliasedGPUResource::GetResource 会解引用未初始化的分配器。将 IA 输入解析独立前移，交给命令绑定检查和原 PSO 键复用，PSO 创建恢复到 GM-07B 放置成功以后。b-fix-phys 的共页实测及负控均通过，附带的 TestGraphTransfers 由于未设置内存报告环境导致缺观测，已补齐原采集参数，继续要求原判据。未改旧脚本。失败日志原样保留，异常转储仅在本机留存。

b-ia 构建后 b-ia-phys 通过。TestPhysicalBuffers 先写两个逻辑对象，g=2 对同一真实资源依次写 [8,16)、[16,24)、[12,16)，同列表一次提交，COPY_DEST 屏障 seq 3、5，整段读取验证空洞。g=3 双队列共享获取，g=4 门控 Compute 读 A，Direct 读 B 可完成，g=5 覆写 B 以单个跨图等待覆盖 Compute 点 2。g=6 第 2 个 Dispatch 覆盖后冲突，槽 1/2，Rejected/Validation、零提交无发布，g=7 覆盖移除冲突，同一 Pass 两次 Dispatch 有序，复核 11 份读回、4 个破坏性负控。TestGraphTransfers 内置范围验证 4326387 字节。b-ia-upload 八例通过。真实设备 Direct、Compute 两队列，折叠、双写、数组非首位置与强制重叠由受控值例验证。未声称运行过真实非法放置或 Draw 写 Shader 的 GPU 分支。

同版 b-ia-gs2 36 例、b-ia-gs1 及 b-ia-regression 六例、b-ia-gs3 的 24 布局、两项边界和 D3D12 16+4 原别名专项均通过。原失败的 legacy/texture 读回正确并输出 PASS。上述套件和 b-ia-phys 均已离线通过。工件与实际调用链对照无新增公开契约、分配器同步或 CPU 排空。

独立交付复审已核对 b-ia 正式结果、b-build 和 b-normal，发现空批次可能触发无寿命 Buffer 的描述符创建。核查 RenderPass::Batch 不丢弃 0 条 Draw 的记录，采纳修订。两位前审只读复核零 Draw 补测后都支持固定。按建议为隔离目录加入已有 StructuredColor Shader、保持 POSITION 布局和内部 Buffer，核对 1 批次 0 Draw、无内部 SRV 绑定、有已提交的附件操作以及 4096 个洋红像素，保留原两条 Dispatch。另用实际数组展开检查下标 1。

修订版 b-empty-phys 由原审查者复核通过。g=7 附件命令 seq11、无 Draw、无图内 SRV 绑定，清屏 4096 像素正确，两次 Dispatch seq14/18 和整资源屏障 seq15 均保留。非首元素经过实际数组展开得到槽位 2、下标 1。b-empty-upload、gs1、gs2、regression、gs3 及相应离线复算全部重跑通过。设计网页 16 个链接核对通过。

最终 OFF 构建 b-empty-build 退出 0 和 BUILD SUCCESSFUL，b-empty-normal 双后端队列及退休均通过。evidence/manifest.json 记录命令、包哈希和条目，commands.zip 含日志和退出码。b-empty-* 是放行版本，其余前缀是修订过程（旧版本不含空批次，不用于最终放行）。逐个核对原文件和 SHA-256，解压到同一空目录并把 b-empty-*-offline 命令的 out/gm6 替换为该目录，六项复算均通过。准备同步 gpu-graph-synchronization 的四项 D3D12 要求，覆盖封装边界、同命令冲突、整资源序列及统一发布。

独立交付复审最终核对 28 个包哈希、修订版原件和磁盘二进制，确认 GS-03 的 46 份报告、内存回归 6 份、普通版 4 份通过，解除空批次阻断并支持归档。
