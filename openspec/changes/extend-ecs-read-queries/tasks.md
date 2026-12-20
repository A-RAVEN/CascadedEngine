## 1. 只读查询

- [ ] 1.1 [US1] 在 Packages/Ecs 增加三项和四项只读回调及 World.Read 重载，保留只读位置重复类型的语义。
- [ ] 1.2 [US1] 复用组件池的小池驱动和槽位查找，检查按声明顺序传参、空交集和每个实体仅访问一次。
- [ ] 1.3 [US2] 将新重载纳入查询深度保护，保证嵌套只读、写入拒绝、异常退出和 Revision 行为。

## 2. 回归与文档

- [ ] 2.1 [P] [US1] 扩展 EcsCore 的独立字典对照，覆盖驱动池轮换、并列、同形异型、移除补位、槽位复用和重复位置。
- [ ] 2.2 [P] [US2] 在 EcsCore 验证 Has、TryGet、嵌套回调抛错与写保护，退出后再次修改并查询。
- [ ] 2.3 [US1] [US2] 运行 dotnet run --project Test/EcsCore -c Release 和 dotnet run --project Test/EcsGame -c Release，保留原断言并记录结果。
- [ ] 2.4 [P] [US2] 更新 ECS 包用法，展示必需项、排除与可选值，说明同步引用边界和顺序约束。

## 3. 编译验证与修复

- [ ] 3.1 [US1] [US2] 运行 build.bat，若失败则分析并修复直到 BUILD SUCCESSFUL。
