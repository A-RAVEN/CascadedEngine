## 1. 可选目标与调度

- [x] 1.1 [US1] 核对 T3a 结果和本地锁定版本，建立可选 CMake 目标，检查错误版本诊断。
- [x] 1.2 [P] [US1] 增加 scheduler 概念、实例身份、connect 惰性和组合测试。
- [x] 1.3 [US1] 实现目标到 scheduler 的映射以及 schedule、connect、start 的调用链。
- [x] 1.4 [US1] 运行 then、continues_on 和 when_all，核对后台、具名队列和主线程身份。

## 2. 终态与原型对照

- [x] 2.1 [P] [US2] 加入预先停止、排队后停止、关闭拒绝及终态内销毁操作测试。
- [x] 2.2 [P] [US2] 验证目标无效、发布失败和业务异常各自的错误通道。
- [x] 2.3 [US2] 实现 receiver 环境停止检查、唯一终态和操作寿命管理。
- [x] 2.4 [US2] 将可选网格原型改用适配器，运行 AsyncMeshTests 和 AsyncMeshStdexecTests，核对结果与关闭。
- [x] 2.5 [US2] 禁用选项并在无 stdexec 环境验证默认构建无需下载。

## 3. 交付与编译

- [x] 3.1 [US2] 在独立网页内写明启用方式、组合示例、主线程推进和完成规则。
- [x] 3.2 [US2] 编译验证与修复：运行 build.bat，若失败则分析并修复直到 BUILD SUCCESSFUL
