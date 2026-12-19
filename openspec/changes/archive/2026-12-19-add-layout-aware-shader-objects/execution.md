# S7 执行记录

基线 1c6fad5。北京时间 2026-12-19 17:55 开始，目标 20:30。后续依次 S8、S8.5、S9、S10、S11、S12、S13。仅当前 PC，沿用 x64-relWithDebugInfo，两端均可本地运行。每项单独归档提交，保留无关场景和数学改动。

## 前审后固定的验收设计 r1

- 独立读题发现两处采样的错误下标求和均为 3，Boundary 对称加和也掩盖交换。S6 已有的 mixed 与 Boundary 分别从当前 SDK 链接反射生成，原生测试用真实反射在 CPU 逐项写入互异哨兵。mixed 不发布、不作为 GPU 通过。检查 tint 80、rough 96、tex 第 9、samp 第 2、end 112/100 及全部相邻项。Boundary 检查 16/0/0 与独立资源。负数、2^32、内层越界扁平后仍在范围、算术溢出均不部分更新。
- 独立验收审查发现多个 Root 不能混库。按库隔离，真实歧义可采用 data 的 DXIL Tree 或同一声明行列主序变体，另测兼容重复与显式模块路径。双实例按模块管理器获取，不借默认后端，交叉传递同名库的真实资源和错误版本引用，保存正确对象与原值。真实换代归 S8.5。
- 两位审查员对 GraphKernels 的正例提出不同处理。已核对 GPUResourceStates.cpp 的 UAV 路径直接用资源 stride，未另设显式视图。与现有 DeferredGraphsTest 的分配对齐，RWStructuredBuffer<float> 的 36 字节声明为 9×4，顶点输入保留 12、双 dispatch 和双像素断言。原 3×12 保留为同总长错误布局反例，另验跨图同名缺失、先设后分配、拒绝后好图仍能提交。核对既有复用样例，不依赖错误步长。
- 真实 C# 调用须经生成的 uint32 入口进入同一原生校验，杜绝隐式 float 转换和仅脚本拦截。验证成功写、错误路径与原值。原生同时验证。构建保留绑定生成检查。外部资源通过所有者公开契约核对实例、类别、访问和视图，可识别的错误赋值时拒绝。图内键在图分配表完整后、提交前核验，失败有字段名及资源名。

两位前审均复核了 r1，确认后再开始执行。原始记录在 out/s7/logs。配置时 CPM 对已有 stb 仍尝试联网，显式指向现有源码后离线配置成功。首次完整绑定对账和随后的托管表面检查均误把带嵌套控制流的方法体识别成新声明，见 build-r2.log、build-r3.log。两处都改为逐层去除实现体，保留原检查。额外检查发现原生 GeneratedGraph 和 ExternalTextureTransfer 的 48 字节缓冲也按顶点布局分配，已参照同一着色器的其他调用改为 12 个 float，保留顶点解释与读回判据。

## 实测

- build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 通过，build-r4.log。CoreTests.exe 全部通过，core-r1.log。check_bindable_audit.py 核对 18 个接口 165 条方法，audit.log。
- GPUBackendTester.exe --backend vulkan 或 d3d12 --test 对应用例 --headless 10 --report 独立路径，CASCADED_LAYOUT_FIXTURES 指向 out/s6。results-r1.json 双实例和图内分配各两端均通过。results-r2.json 前五项两端通过，随后旧托管探针缺窗口系统，日志打印非 ASCII 也触发了环境编码错误，未计通过。按桌面探针条件启用窗口系统并保持 headless，results-r3.json 五项两端通过。每项输出保留同名原始报告及日志。
- python -X utf8 -B Tools/check_generated_graph.py --build out/build/x64-relWithDebugInfo --results out/s7/generated-r2 通过。首次运行打印中文受终端编码影响，保留 generated-r1.log。generated-r2 两端 combined 日志均有真实 uint32 写入被拒、错误码 1015、1.25 保持，原生和托管图读回一致。

## 交付复审与补充回归 r2

首次复审确认原始证据，同时发现可赋值对象能覆盖归属、SetStruct 与直接访问的槽不同步、旧后端 SamplerState 数组只有一项。复核源代码后采纳三项，停止归档。禁止参数存储拷贝和移动，游标通过绑定子对象读写，按元素移除旧槽，复用子对象原有引用语义。旧后端在新布局已验证索引时按反射长度扩容。

补充前审指出同值、复合错误、其他未配资源和只测试内联键都可能掩盖错误。固定 r2 采用实际编译的 Multi，子 Sub 包含 float value 与 StructuredBuffer<float> numbers，外层含 part、filters[2] 和纹理，着色器用到全部字段。复制和移动各有构造、赋值静态禁用断言。双实例交错，以四个不同采样器和第五个越界写值核对两边全部描述、范围内独立索引、资源和字段。保持其余引用完整，按同一空图成功、内联旧键失败、绑定有效子恢复、子中旧键再次失败、重绑后恢复的顺序核对，失败须指向旧键和字段。验证父子双向赋值、重绑后仍存活的旧子更新不改变父值。保留两端通过标记。只证明 S7 对象行为，不据此推断 GPU 采样结果或同 API 多实例。

两位独立审查员已复核 r2，静态断言作为实现回归保护，数组索引直接与常量 0、1 核对。

r2 修订后相同命令重建与重跑。build-r5.log 完整构建通过，core-r2.log 全部通过。results-r4.json 与 results-r5.json 共 24 份单例报告全部通过，两端每种启动顺序的 TestShaderObjects 明确记录两次 Obsolete 缺失、链接子对象和两个采样器检查、两次越界拒绝。out/s7/generated-r3 双端再次通过，包含相同的 1015 保值检查。

复核时发现单禁用内部存储移动仍能从外层 ShaderStruct 移走整份参数。已在 ShaderBlockOwner 禁用复制移动并补齐基类与接口的编译期断言。代码复核确认三项问题均已修正。最终重建 build-r6.log、全量重跑 results-r6.json 24/24、core-r3.log、generated-r4 均通过。

最终独立交付复审通过。复核了基类修订后的二进制时间、24 份报告、26 条 CoreTests 通过记录及两端真实托管日志。下一项 S8 验证嵌套对象到 GPU 的实际写入。
