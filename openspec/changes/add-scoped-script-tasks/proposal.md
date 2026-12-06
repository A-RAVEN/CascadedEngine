## Why

异步网格原型已经证明，同一组引擎 worker 可以独立于帧循环完成计算、交接结果和处理取消。现在需要让 GameScripts.dll 中的玩法和渲染代码通过正式 API 使用这些能力，并保证场景替换和宿主关停时，执行中的托管委托始终有效。

## What Changes

- 在 ThreadManager 和 CSharpHost 之间提供可复用的原生任务提交及收尾入口，首个正式后端使用现有 ThreadManager。
- 在托管引擎程序集公开 `scene.Tasks`。脚本可提交有返回值的计算、按块并行处理快照、等待多个依赖并选择后续计算的执行器。场景、组件和资源操作均无隐式主线程交接。
- 将作用域接入场景注册、替换、注销与宿主关停，定义成功、异常、取消以及委托引用的释放时机。
- 由真实游戏程序集分别运行玩法更新和渲染数据准备。核对串行对照、实际执行位置、失败及关闭时序，并在 Vulkan 和 D3D12 上核对渲染结果。

## Capabilities

### New Capabilities

- `scoped-script-tasks` 定义正式的场景脚本任务接口、执行位置、完成结果、生命周期和游戏侧验收。

### Modified Capabilities

无。现有脚本钩子和场景持久化继续使用现行契约。

## Non-goals

本批范围限于任务接口和两个实际消费者。正式网格异步资产 API、C++ 网格资源类型、stdexec 的产品接入及双后端混合链、通用 ECS 访问调度和性能基准留待单独立项。

## Impact

涉及 ThreadManager、CSharpHost、Scripting/Managed、CAResources/Game、GPUBackendTester 及必要的宿主绑定校验。复用现有引擎 worker、游戏程序集加载和图提交路径。已归档的双实现原型继续作为独立对照。
