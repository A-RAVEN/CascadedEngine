## 1. 双实例宿主

- [ ] 1.1 [US1] 用 build.bat --render-fixtures 准备托管样例，在相同 SDK 和测试输入下运行下述 2.4、2.5 的迁移前双端对照，分别保留 Mesh3D 图像、像素期望和诊断基线。
- [ ] 1.2 [US1] 检查现有模块登记、默认实例获取、ShaderLibrary 挂载、托管缓存与销毁顺序，补齐具名登记和释放时的别名清理，保留旧单端默认入口。
- [ ] 1.3 [US1] 扩展 S7 的 GPUBackendTester 同进程入口，分别构建两张离屏图和两套实际资源，在两端交错使用相同的逻辑记录、同名库与不同颜色标记。
- [ ] 1.4 [US1] 用 S11 伴随模块分别从 C++、C# 验证实际 160/140 步长和两条记录的 axes、pair 输出，按原始输入独立计算期望，交换顺序后再核对。

## 2. 集成与迁移

- [ ] 2.1 [US2] 迁移 Mesh3D 的相机、实例数据和资源绑定到生成接口。保留原始几何上传和按名动态样例。
- [ ] 2.2 [US2] 用原生与托管调用分别验证同进程两后端的逐项读回、交换顺序、单侧成功换代后 A、B、A 读回、失败保护、跨实例错绑及单侧释放。日志包含进程、实例、布局与期望值，失败保留原始输出。
- [ ] 2.3 [US2] [P] 在引擎设计手册用完整网页给出两语言可编译用法，解释资源归属、布局差异、动态入口和兼容边界。
- [ ] 2.4 [US2] 重建 render-fixtures，在两端运行 Tools/check_shader_editor.py，显式传入 S6 的真实 v1 --legacy-dir，核对 legacy-layout、布局漂移和旧路径。
- [ ] 2.5 [US2] 两端运行 Tools/check_viewport_graphs.py 覆盖的 TestReferencedSceneMeshes，比较 camera、reverse、moveNear、restoreNear 和 missingBlock 的像素、诊断及其余绘制次数。
- [ ] 2.6 [US2] 复跑 Tools 下的 check_shader_layouts.py、check_shader_parameters.py、check_shader_compatibility.py、check_project_shader_parameters.py，确认新旧入口及错误保护均有效。

## 3. 编译验证与修复

- [ ] 3.1 [US1] 运行 `build.bat`，若失败则分析并修复直到 BUILD SUCCESSFUL。
