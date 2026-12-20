# Cascaded.Ecs

这是可单独引用的 .NET 8 游戏库。它只依赖 .NET，组件需要满足 `unmanaged` 约束。[移动示例](../../Samples/Ecs/CAResources/Game.cs) 展示了如何接入游戏会话。

## 最小用法

在项目中引用 [Cascaded.Ecs.csproj](Cascaded.Ecs.csproj)。下例可放在控制台工程的 Program.cs 中。

```csharp
using Cascaded.Ecs;

using var world = new World();
var entity = world.Create();
world.Add(entity, new Position(1));
world.Add(entity, new Velocity(0));
world.Set(entity, new Velocity(2));
world.Query<Position, Velocity>(
    static (Entity _, ref Position p, in Velocity v) => p = new Position(p.X + v.X * 0.5f));
System.Console.WriteLine(world.Get<Position>(entity).X); // 2

readonly record struct Position(float X);
readonly record struct Velocity(float X);
```

## 生命周期与访问

- 由一个调用方驱动世界。实体句柄只在创建它的世界和当前代数内有效。销毁实体会移除全部组件。销毁世界后，`IsAlive` 返回 false。不要把句柄或槽位写入场景文件。
- `Add` 添加，`Set` 替换已有值，`Get` 返回副本。对有效实体，`Has` 和 `TryGet` 可以判断组件是否存在。无效句柄、重复添加、读取或删除缺失组件会抛出异常。
- `Query<A, B>` 在交集内提供可写 A 和只读 B，两种类型必须不同。`Read<A, B>` 同时只读。引用仅在同步回调内有效。删除时会用末行补位，不应依赖遍历顺序。
- 查询中需要删除实体时，先收集句柄，退出查询后再销毁。回调抛错后访问限制解除，已完成的写入仍然保留。每次可写查询结束都会推进 `Revision`，包括空查询与抛错退出。

## 收集多个必需组件

下面的工程把位置、网格和表面设为必需项。隐藏标记只影响排除，颜色覆盖可缺省。将第四个标记加入泛型参数和回调，就能单独收集投影对象。

```csharp
void Collect(World world)
{
    world.Read<Position, Mesh, Surface>(
        (Entity e, in Position p, in Mesh mesh, in Surface surface) =>
        {
            if (world.Has<Hidden>(e)) return;
            uint color = world.TryGet<Tint>(e, out var tint) ? tint.Color : surface.Color;
            System.Console.WriteLine($"{mesh.Id} at {p.X} uses {color:X8}");
        });
    world.Read<Position, Mesh, Surface, CastShadow>(
        (Entity e, in Position p, in Mesh mesh, in Surface surface, in CastShadow tag) =>
        {
            if (!world.Has<Hidden>(e)) System.Console.WriteLine($"Shadow {mesh.Id}");
        });
}

readonly record struct Position(float X);
readonly record struct Mesh(int Id);
readonly record struct Surface(uint Color);
readonly record struct Tint(uint Color);
readonly record struct Hidden;
readonly record struct CastShadow;
```

`Read` 的二至四个位置均按声明顺序传入。重复类型指向同一份数据，每个匹配实体仍只访问一次。遍历顺序没有保证。可嵌套只读查询，引用只在同步回调期间有效。需要延后使用时复制所需的值。等最外层查询结束再写入或释放世界。正常返回或抛出异常都不会因只读查询改变 `Revision`。

## 工程接入

示例工程在 `IProjectModules.RegisterModules` 中登记 World 和 MovementSystem。宿主每轮游戏创建一组实例，结束时释放世界。普通代码可用 `update.Modules.TryGet<World>(out var world)` 查询，编辑器空闲时取不到实例。

打开 [Movement.scene](../../Samples/Ecs/CAResources/Movement.scene) 后试玩。[示例脚本](../../Samples/Ecs/CAResources/Game.cs) 从当前试玩副本导入两个同名对象，按 UUID 选择初始 x 为 1 的对象，每秒沿 x 移动 2 个单位，另一个保持在 −1。停止后编辑文档保持原值。示例只验证数据更新，未登记绘制管线。可用 [编辑器验收](../../docs/testing.md#可选-ecs) 核对每轮读数。

默认示例采用同步的 `MovementSystem.Step`。通过 [ParallelMovement.For(world)](../../Samples/Ecs/Movement/ParallelMovement.cs) 取得同一世界的分块对照实现。先调用 `Start(scene, dt)`，在后续更新中轮询 `TryCommit(scene)`。等待期间避免再次推进模拟。任务只处理值快照，提交时检查激活状态、取消标记、世界修订号和实体有效性。失败会向调用方传播，过期结果会被丢弃。两种实现应分开测试。
