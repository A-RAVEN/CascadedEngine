## 1. 工程场景投影

- [x] 1.1 [US1] 通过项目显式选择 ECS，读取公开快照，按文档代次和 UUID 维护位姿、几何与已知组件，验证增删和同 UUID 换文档。同代次删除用项目快照独立验证。
- [x] 1.2 [US1] 接入编辑预览和旧场景回退，核对编辑器空闲时无玩法模块或更新，运行 Tools/check_ecs_optional.py。
- [x] 1.3 [P] [US1] 准备旧场景、带扩展记录场景、相同 UUID 的第二文档和独立实体集合预期，按设计的锚点、色值和非绘制对照核对实际查询。

## 2. 会话与回归

- [x] 2.1 [US2] 接通未保存快照、试玩独立会话、停止与重启，确保玩法写入不会改变编辑快照。
- [x] 2.2 [US2] 处理候选隔离和退役清理，验证试建失败后旧画面可用，重试后旧映射失效。
- [x] 2.3 [US1] [US2] 在当前构建目录运行 python -B Tools/check_game_modules.py --ecs --backend vulkan --build-dir <构建目录>，复核已有 EcsEditor 空闲和会话断言。
- [x] 2.4 [US1] [US2] 扩展并运行 TestEditorAgentControl 的 Mesh3D 路径，用实际编辑和试玩核对集合、画面位置、旧工程和重载前后状态。按设计在独立目录运行 Tools/check_mesh_views.py 和原 --ecs 回归。

## 3. 文档与编译验证

- [x] 3.1 [P] [US1] [US2] 在引擎网页手册直接演示编辑投影和试玩隔离，不链接源码或 Markdown。
- [x] 3.2 [US1] [US2] 运行 build.bat，若失败则分析并修复直到 BUILD SUCCESSFUL。
