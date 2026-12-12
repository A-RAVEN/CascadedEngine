## MODIFIED Requirements

### Requirement: 编辑器启动导入失败时可使用上次成功的工程库

以下网格回退的预览读数在登记了示例管线的工程中验收；库挂载本身 MUST 不安装绘制管线。

编译任一工程 shader 失败时，导入器 MUST 保全上次成功的整库与清单。编辑器 MUST 只从当前工程为当前后端配置的产物位置选用通过校验的版本，并在 Console 中分别说明本次编译结果与实际挂载结果。

#### Scenario: 空工程没有声明工程 shader 库

- **WHEN** 工程未配置待挂载的工程库、没有 shader 源码或历史产物，以正常编辑器入口打开
- **THEN** 编辑器只依赖自身 UI 库，Project 可保持未挂载，无工程 shader 编译或挂载失败诊断；显式请求的库缺失仍按挂载错误处理

#### Scenario: 多模块工程部分编译失败，使用上次成功的完整库

- **WHEN** 同一工程已成功生成可绘制红色网格的库，将对应源码改为绿色，同时让另一个模块编译失败，再从正常入口启动编辑器
- **THEN** 上次产物与清单的字节 MUST 保持完整且与上次成功时相同，SceneView MUST 读回红色，Console MUST 显示失败源路径、编译错误及正在使用的上次成功版本摘要
- **AND** 修复失败模块、重新导入并重启后，SceneView MUST 读回绿色，实际挂载摘要 MUST 与新清单相符

#### Scenario: 旧产物校验失败也能打开工程

- **WHEN** 工程源编译失败，本工程旧 .shLib 与其清单摘要不符，另一工程有同后端的有效同名库
- **THEN** Project MUST 保持未挂载，Console MUST 同时显示源文件的编译错误和旧产物的校验错误，编辑器仍可操作且场景中的其他有效批次继续绘制

### Requirement: 场景持久化与已有绘制入口兼容

以下场景路径与网格用例 MUST 使用显式采用该资源格式的工程管线。

已有只含路径的场景及原生、C# 调用 MUST 按 Project 解析。显式指定其他库的场景 MUST 往返保存稳定库名与库内路径，独立于当前设备和挂载顺序。

#### Scenario: 原有场景继续显示

- **WHEN** 打开原有 v1、v2 和 v3 场景，使用只传 shader 路径的既有接口预览或试玩
- **THEN** 场景使用 Project 中的 shader，原有场景版本及字段按既有规则往返

#### Scenario: 保存对其他库的引用

- **WHEN** 场景实体引用第三个具名库的 shader，保存后在不同挂载顺序下重新打开
- **THEN** SceneView 和试玩仍绘制同一库内 shader；缺库时报告该引用并保留场景数据

### Requirement: 工程 shader 与编辑器 UI 独立交付和绘制

编辑器 MUST 用 Editor 产物绘制 ImGui，包括字体、控件和 SceneView 外部纹理的合成；工程管线 MUST 自行选择场景内容的 shader；以下网格场景采用显式配置的示例管线。工程库构建或装入失败 MUST 保留可操作的编辑器及可读的诊断。

#### Scenario: 项目自行定义全透明的 ImGui shader

- **WHEN** Project 编译了与 Editor 同路径且输出全透明的 ImGui shader，在 SceneView 和试玩中展示一个带工程 shader 的场景
- **THEN** 场景像素反映工程 shader，最终合成画面仍可辨认字体和控件，用户能操作面板并看到状态变化

#### Scenario: 通用 ImGui 宿主选择自己的库

- **WHEN** 独立 ImGui 宿主只挂载自定义名称的 UI 库并在初始化上下文时传入该库的 shader 引用
- **THEN** 即使设备没有名为 Editor 或 Project 的挂载，字体、控件和外部纹理也 MUST 通过同一指定库的程序与参数块完成绘制

#### Scenario: 生产启动入口打开含网格场景时工程库不可用

- **WHEN** 从正常编辑器入口打开含工程 shader 网格的 .scene，Editor 有效，分别使用无 Project 产物且无法导入、损坏的工程产物、以及工程源编译失败且无可用旧产物的隔离工程
- **THEN** 编辑器 MUST 持续出帧并允许点击 Console，显示库名、后端、失败路径和原因。SceneView MUST 提示不可绘制并显示本帧清屏或占位。保存、重新打开后实体、网格与 shader 引用仍完整，修复工程并重新导入、重启后网格恢复显示

#### Scenario: 失败仅影响使用该 shader 的批次

- **WHEN** 同一场景中一个批次引用缺失条目，另一个批次引用已挂载库的有效 shader
- **THEN** 缺失条目 MUST 有带库名和路径的诊断，有效批次和编辑器合成 MUST 继续输出预期像素

#### Scenario: 工程浏览视图只列工程拥有的 shader

- **WHEN** 枚举迁移后的默认工程，并枚举一个额外自带 Shaders/Imgui.slang 的隔离工程
- **THEN** 两个工程库 MUST 保留原有资产路径与源映射规则，默认工程的源码和库模块列表均 MUST 排除编辑器自带的 ImGui，隔离工程 MUST 展示自己的同名源码及相应工程库模块。两个视图均不得出现 Editor 产物或挂载清单
