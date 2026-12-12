## Context

GameScriptVersion.Instantiate 发现游戏入口并登记绘制管线，Retire 释放脚本、worker 和可回收加载上下文。GameAssembly 管理候选版本。EditorScenePlay 每轮创建 GameSession，普通运行由 Host 持有会话。OnStart 属于脚本版本，不能充当每轮试玩的起点。

## Goals / Non-Goals

让独立库只依赖公开托管契约即可组合，验证版本与会话两层所有权。保留现有脚本、绘制、资源、worker 的入口。暂不引入世界模型、每帧模块回调或通用服务容器。

## Decisions

### Package、Module、System 各自负责什么

Package 是构建和引用单元，沿用 .csproj 与 ProjectReference。一个包可导出多个模块，也可仅含普通类型。Module 是工程显式登记的能力及其会话工厂。System 是未来处理世界数据的执行单元，由 ECS 设计其查询、依赖和调度。模块依赖只决定创建与释放次序。

### 工程显式组合

参照 IProjectRendering，由游戏入口可选实现 IProjectModules.RegisterModules。汇总同一版本全部入口后封闭登记表。避免扫描依赖程序集或靠静态初始化自注册，以免未选择的包执行代码。以下为建议调用形态，名称可在实现时调整。

```csharp
public void RegisterModules(GameModules modules)
{
    modules.Add<ISampler, ICounter>(counter => new Sampler(counter));
    modules.Add<ICounter>(() => new Counter());
}
```

首版每个工厂提供一个引用类型契约，以实际 Type 标识。依赖由工厂的类型参数显式给出，允许零个或多个，提供者持有自己创建的资源。构建时由项目引用解决程序集可见性。版本登记时拒绝重复、缺失和环，按拓扑顺序生成创建计划，就绪项按登记顺序选取。比强制工程手排顺序更容易诊断跨包错误。

### 会话持有实例

在首次有效游戏更新前按计划创建一次，编辑器空闲和 SceneView 绘制不触发创建。通过 GameUpdateContext 提供当前会话的强类型读取入口，未启用时可查询到缺失。消费者在初始化时直接接收依赖，批量循环无需逐实体查表。沿用 GameSession.Lifetime 的结束路径，确认回调停止后逆序释放 IDisposable，清空索引。若已有寿命管理器负责释放整组实例，单个实例不再重复登记。

### 失败与版本边界

登记只构建描述，不持有会话资源。候选在发布前完成校验，错误通过现有重载诊断返回。版本退休时清除工厂、类型和委托引用，禁止进程级缓存。会话工厂抛错或返回空值时终止本轮，按逆序清理已返回的实例，失败工厂自行清理尚未交出的资源。会话失败不会撤销已发布的脚本版本。

## Risks / Trade-offs

- 脚本可能把对象保存在静态字段。宿主保证清除自身引用，包需在释放时解除外部订阅。以跨轮事件计数和旧加载上下文弱引用检测泄漏。
- 首版只支持每种契约一个提供者。需要多个实例的包可自行暴露集合，等出现真实需求再设计命名选择。
- Jolt 与模块框架共享会话和版本的释放路径。实现前核对释放顺序，以纯托管包独立验收，避免引入对 Jolt 构建的依赖。

## Migration Plan

先接入空登记路径，再加入独立测试包。现有工程按原样运行。回退时删除示例的入口声明和包引用即可恢复空路径，无场景格式迁移。

## Open Questions

ECS 的世界是否由模块创建、哪些契约应进入核心，留给后续移动系统原型验证。
