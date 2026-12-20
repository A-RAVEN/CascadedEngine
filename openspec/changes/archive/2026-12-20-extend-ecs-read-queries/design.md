## Context

World 用 ComponentPool<T> 保存稠密值和槽位索引。Read<A,B> 遍历较小池，通过实体槽位在另一池查找。现有 EcsCore 已覆盖只读嵌套、移除补位、失效句柄与异常退出。渲染工程需要三个必需项及偶尔的第四个标记。

## Goals / Non-Goals

让工程能直接表达 Read<Pose,Geometry,Surface> 和 Read<Pose,Geometry,Surface,CastShadow>。类型由调用者定义。Surface 可以直接是工程中的 AssetHandle<StandardMaterial> 别名，ECS 包只约束 unmanaged，无需识别资源或泛型实参。保留 unmanaged、单一驱动方、同步回调以及双组件行为。本次不引入并行读写、查询语言或场景适配。

## Decisions

1. 增加同名泛型委托与 Read 重载，实体参数在前，组件按声明次序以 in 传入。只读位置允许重复类型，沿用 Read<A,A> 语义。每行只回调一次。
2. 沿用小池驱动。一次查询开始时取得各池，缺池或空池直接结束。遍历最小池的稠密槽位，在其余池查索引。避免扫描全世界、逐行构造对象数组或临时交集。调用者不得依赖稠密次序。
3. 在同步回调中通过当前 world 实例的 Has<Hidden> 跳过排除项，用 TryGet<Tint> 选择覆盖值。二者均为同步成员读取，排除发生在回调内。若后续需要按负条件直接裁剪遍历范围，再用实测决定是否增加专门接口。
4. 共用现有查询深度和异常恢复规则。引用的有效期到本次回调结束。允许嵌套读，任意深度禁止可写查询、结构修改、外部写入与销毁世界。纯读正常返回或抛错都不改变 Revision。

## Risks / Trade-offs

不同池成为最小池时，按遍历位置配对会误取其他实体。用固定种子字典按完整实体身份对照，分别让每个池最小并覆盖并列、缺项、槽位复用和相同字段的不同类型。比较无序集合、次数和各位置的值。两组件行为和原写回规则保留。

## Migration Plan

纯增量接口。沿用 dotnet run --project Test/EcsCore -c Release 与 dotnet run --project Test/EcsGame -c Release 两个本地入口。案例有限，断言失败或进程失败即不通过，不设推测的性能门槛。
