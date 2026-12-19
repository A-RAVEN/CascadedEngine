## 1. 反射契约与输入

- [x] 1.1 [US1] 把本 change 的 fixtures 六例与现有 Boundary.slang 分别用独立内容根和库纳入 Test/ShaderParameters。固定版本、编译选项和两种目标，记录当前 SDK 的旧库基线。按 execution.md r1 重跑独立探针。
- [x] 1.2 [US1] [P] 定义版本化的类型、值布局、范围与使用路径描述，核对相同全名、不同容器和矩阵存储的案例。
- [x] 1.3 [US1] 留存双端真实 Mesh3D v1、v2 库与配套清单，核对内容、来源及摘要，登记 S13 使用的 --legacy-dir 路径。

## 2. 导出与库发布

- [x] 2.1 [US2] 从链接结果递归收集字段、各维数组步长、范围和子对象，区分相对值、空间、缺失和零。
- [x] 2.2 [US2] 让工具和两端导入器共享描述构建。增加 shLib-v3 读写、跨模块同名逻辑冲突保护及清单同步发布，保留旧查询和 v2 兼容。
- [x] 2.3 [US2] [P] 用独立解析器核对新旧库与清单，区分 SDK 和格式变化，验证损坏输入不覆盖已有产物。

## 3. 验证

- [x] 3.1 [US2] 扩展并运行 Tools/check_shader_layouts.py、Tools/check_shader_compatibility.py，逐例比对两目标导出与库内描述，验证 data 双容器和 Boundary 三路径。multi、mixed 仅检查原始反射，记录产物限制交 S12。
- [x] 3.2 [US2] 覆盖同库兼容变体、跨模块 FieldDrift 拒绝、同位置矛盾、未知键混入及旧代码主序漂移，确认失败不替换库或清单。
- [x] 3.3 [US2] 独立验证两端完整测试工程的新版固定摘要，保留旧摘要和七项反例。同步更新版本检查，分别运行 GPUBackendTester 的 TestCSharpImporter 至后续导入、失败、释放和重扫全部结束。

## 4. 编译验证与修复

- [x] 4.1 [US1] 运行 `build.bat`，若失败则分析并修复直到 BUILD SUCCESSFUL。
