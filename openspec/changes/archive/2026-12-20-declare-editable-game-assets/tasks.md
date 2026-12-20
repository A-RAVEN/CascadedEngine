## 1. 声明与创建菜单

- [x] 1.1 [US1] 扩展 AssetType 和菜单元数据，生成按版本管理的描述，覆盖同后缀、冲突及旧 JSON。
- [x] 1.2 [P] [US1] 扩展 Tools/check_asset_codecs.py，以两种 .mat 和非材质配置检查默认值、独立 JSON 及非法声明。检查不同非零默认值和跨包菜单冲突，失败后目录不变。
- [x] 1.3 [US1] 先改 PROTOCOL.md，再同步 TypeScript、C# 与协议断言，验证资产列表仍为 path/kind 两项，旧端不出现创建能力。
- [x] 1.4 [US1] 在资产树接入目录菜单、图标、选中和过期响应处理，按能力启用动作。

## 2. 受控落盘与验证

- [x] 2.1 [US2] 在资产层完成单项创建和回滚，核对分根、同根、已登记、重名、路径越界及第二目标失败。GameInputTests 以临时目录核对目标冲突、链接与设备名，同根只提交一次，独占移动第二项失败和两文件已存在时发布抛错分别检查恢复及重试。
- [x] 2.2 [US2] 连接宿主创建和刷新，核对重复提交、仅源存在、仅产物存在、仅登记存在和换版后同 ID 的旧菜单被拒绝，登记错误不覆盖原状态。核对未保存资产，先查已有登记与默认字段再独立 Load。
- [x] 2.3 [P] [US1] 在 EditorWeb 运行 npm run build，再运行 python -B Tools/check_asset_codecs.py，保留原诊断及重命名验收。
- [x] 2.4 [US1] [US2] 扩展并运行 GPUBackendTester 的 TestEditorAssetBrowser 和 TestEditorAgentControl，用实际菜单创建并比对源、产物、登记与选中截图，复跑既有场景操作和过滤。以独立进程运行 TestCefWebPanel 复核实际过滤。对比无能力与重载工程，检查两种分类、未知版本、错后缀、迟到选择和未授权动作。

## 3. 文档与编译验证

- [x] 3.1 [P] [US1] [US2] 在引擎网页手册直接演示声明后缀、菜单和新建文件，不链接源码或 Markdown。
- [x] 3.2 [US1] [US2] 运行 build.bat，若失败则分析并修复直到 BUILD SUCCESSFUL。
