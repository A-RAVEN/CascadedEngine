## Why

S18 · 编辑器已能在同一进程内重载 C#，项目 Shader 仍缺少从保存到更新视口的完整路径。布局变化时，先替换库或先激活脚本都会让工程短暂地使用不匹配的版本。

## What Changes

- [US1] 保存项目 Shader、依赖或工程清单后，在编辑器后台调用 S14～S17 管线，自动完成编译、反射、CodeGen 和必要的项目 C# 编译。
- [US2] 协调编辑器 GameScriptCompiler、GameAssembly 和所有相关后端的项目库切换。保留上一可用版本、未保存文档和当前试玩，允许修正后再次保存恢复。

## Capabilities

### New Capabilities

- `editor-project-shader-reload` 规定在同一编辑会话安全更新项目 Shader、生成代码和脚本。

### Modified Capabilities

无。沿用 editor-game-script-reload、shader-library-mounts 与 graph-parameter-snapshots 的约束。

## Non-goals

不重载引擎或编辑器内建库，不编译、加载项目 C++ 模块，不迁移正在试玩的游戏状态。

## Impact

依赖 S17（`cache-shader-build-dependencies`）。涉及编辑器宿主、脚本与资源重载、公开的 Shader 库版本管理、工程生成、Mesh3D、Console 与网页手册。
