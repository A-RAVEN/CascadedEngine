# ECS 框架设计调查

2026-12-06 · CascadedEngine 阶段 5/6 设计参考

**建议以 Flecs 为整体架构的首要参考。** 它把实体、关系、查询、预制体和系统放在同一个世界模型里，适合研究场景树怎样成为可查询、可编辑的数据。对 CascadedEngine，另外三套框架各回答一个切身问题：Unity Entities 解释编辑数据如何转换成运行时布局，Bevy ECS 解释调度器如何得知谁能并行，EnTT 解释读回组件后怎样恢复实体之间的引用。[Flecs 关系模型](https://www.flecs.dev/flecs/Relationships.html) · [Unity Baking](https://docs.unity.cn/Packages/com.unity.entities@1.0/manual/baking-overview.html) · [Bevy Query](https://docs.rs/bevy_ecs/latest/bevy_ecs/system/struct.Query.html) · [EnTT 快照与存储](https://skypjack.github.io/entt/md_docs_2md_2entity.html)

## 四套框架的设计取舍

| 框架 | 它怎样解决问题 | 用在本引擎时要考虑什么 |
| --- | --- | --- |
| Flecs | 用“关系类型、目标实体”组成的 pair 表达实体图。预制体本身也是实体，实例可以共享或覆盖组件。系统遍历数据时可以暂存结构变更，再合并。 | 当编辑器需要查询某个父对象的全部子对象、或解释实例覆盖了模板的哪些值时，关系值得进入查询模型。对于频繁变化且目标很多的关系，需评估关系分布带来的表碎片。[关系与存储代价](https://www.flecs.dev/flecs/Relationships.html) · [预制体](https://www.flecs.dev/flecs/PrefabsManual.html) · [系统与 staging](https://www.flecs.dev/flecs/Systems.html) |
| Unity Entities | 相同组件组合归入同一 archetype（原型），查询可按原型选出整批实体。增删组件可能令实体迁移。Baking 将作者编辑的数据转换为运行时实体与组件。 | 导入网格时，场景文件可以保存资源引用和 Transform，加载后再生成渲染所需的数据。频繁添加和删除状态组件会付出迁移成本，应与每帧批量遍历的收益一起测。[原型与结构变更](https://docs.unity.cn/Packages/com.unity.entities@1.0/manual/concepts-archetypes.html) · [编辑数据与 Baking](https://docs.unity.cn/Packages/com.unity.entities@1.0/manual/baking-overview.html) |
| Bevy ECS | 系统通过查询签名声明读取和写入哪些组件。访问范围越精确，调度器越有机会并行执行。组件可选用适合批量遍历的表存储，也可选用便于增删的稀疏集。 | C# 系统可在编译期生成访问描述，交给已有 worker 执行。读写冲突说明两个系统需要协调，哪个先运行还应由玩法依赖表达。[系统查询与访问冲突](https://docs.rs/bevy_ecs/latest/bevy_ecs/system/struct.Query.html) · [两类存储](https://docs.rs/bevy_ecs/latest/bevy_ecs/component/enum.StorageType.html) |
| EnTT | 按组件类型使用稀疏集存储，通过 view 或 group 遍历组合。快照可选择要保存的组件，archive 负责字段编码。向已有世界加载时，continuous loader 提供源实体到目标实体的映射。 | 可以先实现组件池和少量有用的查询。世界加载器负责实体映射，C# 生成代码负责组件字段，两者可以分别验证。[Registry、View、Group 与快照](https://skypjack.github.io/entt/md_docs_2md_2entity.html) |

## 用一个敌人区分三种持久化需求

假设敌人有位置、生命值和攻击目标，还会在运行时获得中毒状态。编辑器、存档和渲染对同一实体需要的数据不同。

| 使用场景 | 应保存或重建的内容 |
| --- | --- |
| 编辑敌人模板 | 保存网格资源路径、出生位置和初始生命值。实例化时可以从模板构造多个实体，每个实体独立承受伤害。 |
| 保存进行中的游戏 | 保存实体稳定 ID、当前生命值、当时实际挂载的中毒组件及剩余时间。攻击目标按目标实体的稳定 ID 记录，以便重开后恢复指向。 |
| 恢复渲染 | 根据资源引用和位置重新生成可见实例与 GPU 资源。组件在内存中的行号、查询缓存和 GPU 句柄只在当前运行期间有意义。 |

现有 C# 场景已经给实体分配持久 UUID，实体上的 Transform 和 MeshRenderer 则是固定字段。已归档的序列化方案能从标记的资源根类型递归到嵌套结构体。因而固定字段的敌人模板可以成为它的消费者；保存运行时任意添加的组件，还需要枚举该实体的持久组件，并根据稳定组件类型 ID 找到对应读写器。[场景数据模型](../Scripting/Managed/Scene/Scene.cs) · [场景格式](../Scripting/Managed/Scene/SceneCodec.cs) · [资源生成设计](../openspec/changes/archive/2026-12-06-generate-csharp-asset-codecs/design.md)

**建议为普通数据保留独立生成入口。** 以 C# 值类型 `Health` 为例，它应能独立获得强类型 Read/Write 并完成往返测试。资产层另行提供资源路径、工厂和注册表接入。将来 ECS 可登记“组件类型 ID → 生成的读写器、挂载操作”；字段访问和组件发现都可使用构建产物。验收世界加载时，先让目标世界按不同顺序创建实体，再用持久 ID 恢复攻击目标，可以发现误将旧运行时编号写入文件的问题。

## 并行系统怎样接入现有 worker

以同一帧的三个系统为例，移动读取 Velocity 并写 Position，中毒结算读取 Poisoned 并写 Health，两者访问的数据可独立处理。渲染提取也读 Position；若它需要本帧移动后的坐标，就声明“移动完成后再提取”。中毒结算发现生命值归零时可记录“新增 Dead 组件”，等依赖旧布局的查询结束，再由取得结构写权限的执行器应用。这里需要确定的是数据何时可见、谁有写权限，执行线程可由调度器选择。

已有 `scene.Tasks` 能运行分块计算，在场景失效后拒绝旧结果写回。ECS 仍需描述系统的访问集合、结构变更和先后关系。Unity 的命令缓冲展示了延迟变更的用途，其文档中的主线程回放是该引擎的实现约定。CascadedEngine 可把回放条件定义为取得相应世界的写权限。[场景任务接口](../Scripting/Managed/ScriptTaskScope.cs) · [Unity 命令缓冲](https://docs.unity.cn/Packages/com.unity.entities@1.0/manual/systems-entity-command-buffers.html)

## 何时值得给 ECS 立项

- **当前序列化工作**可以先验证独立组件值的读写。随后用持久网格引用打通对象的绘制、编辑、保存和重开，得到真正的编辑数据与运行时数据转换案例。
- **当验证游戏需要动态组件组合时**，用“添加中毒 → 保存 → 重开 → 中毒继续结算”检验世界持久化。用两个互相引用的实体检验加载顺序，再用两个无冲突系统和一个渲染消费者检验并行与依赖。
- **存储选型留给同一玩法负载对照。** 固定实体数和可见输出，分别测稳定组件组合下的批量移动、频繁增删状态时的耗时和内存占用。记录整帧及结构变更阶段的耗时，再决定采用按原型分块、按组件建池，还是只给高频变化的组件使用稀疏集。本次调查提供设计依据，项目内性能数据需由该原型取得。
