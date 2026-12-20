## Context

AssetDatabase.GetLoadedGameResource 能取得已登记的游戏资源，包括尚未落盘的值。GameResourceReload 以现有登记槽暂存候选数据，失败回退。当前路径和资源对象都不能直接存入 unmanaged 组件。相同路径释放后可能指向完全不同的资源。

## Goals / Non-Goals

允许工程在准备阶段取得强类型句柄，在运行时复用同一登记值。首批 T 为已登记的游戏数据资产类型，沿用现有 AssetType 和 GeneratedAssetCodec。持久资产标识、自动加载、原生句柄及全局缓存均不属于本项。

## Decisions

1. 由资产层提供可释放的访问作用域，拟用 Acquire<T>(path) 和 TryResolve<T>(handle, out value)。AssetHandle<T> 仅含值型身份，类型参数只用于静态约束。用真实资源类作为 T，通过 where U : unmanaged 的消费点验证。句柄不持有对象、字符串、委托或原生指针。AssetHandle<StandardMaterial> 和 AssetHandle<FoliageMaterial> 是不同的闭合值类型，项目可直接用于 World.Add 和 World.Read。落盘引用属于 ASSET-03 的 AssetRef<T>，不能把本域编号写入文件。
2. 作用域绑定资产库和当前脚本版本，由调用方控制使用期。局部索引记录原登记身份、类型和路径，不复制载荷，不另建资源所有者。优先复用资产层已有登记信息。正常解析走内存，不触发磁盘加载、注册或替换。场景多处引用同一资源时读取同一对象。句柄跟随原登记的有效内容更新，调用者在消费时重新解析。后续编辑器保存同一资产需保持登记身份，显式释放再登记则必须失效。声明类型错误或路径未登记时给出可定位诊断。
3. 解析同时核对作用域与当前登记身份，不能仅凭路径、数组下标或哈希判等。默认值、跨域、已释放、登记替换和版本退役必须失效。选择域内不复用编号或明确的代数校验，计数耗尽时拒绝分配。销毁域仅释放自身记录。候选作用域只能访问候选可见数据，旧域不可窥见暂存载荷。失败后旧域恢复，成功后新版本按项目引用重新取得句柄，旧域不保活可卸载程序集。
4. 使用项目现有游戏数据资源链路建立真实验收。扩展 Test/Fixtures/GameScriptReload 的 ReloadSettings 与 TestEditorAgentControl 对应验收路径。通过原有宿主运行前后切换、失败回退和同路径替换，在测试夹具内记录结论。既有资源值 73、失败候选 101、工厂和旧程序集回收断言保持。

## Risks / Trade-offs

运行期编号无法跨进程还原。文件只保存工程原有引用，后续可用 3D-08 的稳定身份替换路径。生成资源的持有者及类型登记属于资产层，ECS、项目和编辑器只调用公开入口。显式借用的对象仍由调用方遵守其使用期。

## Migration Plan

原有 AssetDatabase 调用不变。在隔离工作目录用 CASCADED_RELOAD_ACCEPTANCE=1 和既有 GPUBackendTester.exe --test TestEditorAgentControl --backend vulkan --headless 10 --report report.json 运行一次完整脚本回归。沿用现有各阶段超时和退出检查，核对报告、夹具事件和原生记录。该用例核对托管资产，不引出图形后端特有结论。
