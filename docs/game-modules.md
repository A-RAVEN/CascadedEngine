# 在游戏工程中组合托管模块

在游戏的 `.csproj` 中用 `ProjectReference` 引入库，把包源码放在游戏内容目录之外，避免同一份类型编译进两个程序集。引用包后，在任意 `IGameScript` 入口上实现 `IProjectModules`，显式选择本工程需要的能力。宿主只检查游戏入口，不遍历引用库寻找模块。

以下示例为方便试用把类型写在一起。实际工程可将计数器与采样器放入各自的类库，采样器引用定义计数器契约的库。

```csharp
using Scripting.Managed;

public interface ICounter { int Value { get; set; } }
public sealed class Counter : ICounter { public int Value { get; set; } }
public sealed class Sampler(ICounter counter)
{
    public int Read() => counter.Value;
}

public sealed class Game : IGameScript, IProjectModules
{
    public void RegisterModules(GameModules modules)
    {
        modules.Add<Sampler, ICounter>(counter => new Sampler(counter));
        modules.Add<ICounter>(() => new Counter());
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update)
    {
        if (!update.Modules.TryGet<ICounter>(out var counter)) return;
        counter.Value++;
        int sample = update.Modules.Get<Sampler>().Read();
        System.Diagnostics.Debug.Assert(sample == counter.Value);
    }
}
```

## 注册与更新

每个脚本版本汇总所有入口的登记。第一个类型参数标识提供的契约，其余类型参数声明依赖。即使先登记采样器，宿主也会先创建计数器。重复提供、缺失依赖及循环依赖都会阻止版本发布。调度每帧工作的顺序由游戏决定。

编辑器空闲时也可能收到更新，使用 `TryGet` 处理缺失的能力。试玩和普通运行期间，同一会话的所有脚本共享实例。每轮试玩都会从新计数器开始。不要把实例缓存到跨轮字段，也不要自行释放宿主管理的实例。

## 所有权与错误

登记阶段只描述工厂。工厂成功返回后，宿主接管实例，结束时逆序调用 `IDisposable.Dispose`。模块应在此解除事件订阅。工厂抛错前尚未交给宿主的资源由工厂自行清理。创建失败时，宿主释放已创建的实例并结束本轮。释放异常会写入日志，后续清理继续执行。

试玩期间完成的脚本重编译在停止后才可切换。候选登记失败保留旧版，已发布版本的会话创建失败不会回滚代码。移除包时一并删除登记、使用代码与项目引用，清理构建输出后再验证。
