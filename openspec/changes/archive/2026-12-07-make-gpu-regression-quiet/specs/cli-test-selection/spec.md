## MODIFIED Requirements

### Requirement: 按名运行测试

系统 SHALL 支持 `--test <name>` 定向运行。未给套件与用例时保留旧的常规序列，显式套件按其成员执行。名称不存在时 SHALL 输出错误并返回 1。

#### Scenario: 运行指定测试

- **WHEN** 运行 `GPUBackendTester.exe --test TestSimpleTriangle`
- **THEN** 仅执行指定用例

#### Scenario: 运行不存在的测试

- **WHEN** 指定不存在的测试名称
- **THEN** 错误输出到 stderr，退出码为 1

#### Scenario: 运行所有测试

- **WHEN** 直接启动 tester 且未指定套件或测试名称
- **THEN** 按原有顺序运行常规序列，独立用例仍可按名运行

### Requirement: Headless 帧数控制

指定 `--headless <N>` 且 N > 0 时，每个带渲染循环的用例 SHALL 在 N 帧后自动退出。套件及用例决定渲染目标和窗口可见性。

#### Scenario: Headless 模式

- **WHEN** 运行 `GPUBackendTester.exe --suite quiet --headless 10 --test TestSimpleTriangle`
- **THEN** 实际绘制 10 帧并自动退出，整个过程无可见窗口且不激活前台

#### Scenario: 正常模式不受影响

- **WHEN** 按现有方式单跑交互绘制用例，未指定套件和帧数
- **THEN** 保留原窗口和等待用户关闭的交互流程

## ADDED Requirements

### Requirement: 按套件选择运行范围

tester SHALL 支持 `--suite quiet|desktop`。仅给套件时运行该套件，合用 `--test` 时仅运行该套件内的指定用例。原有按名入口、列举、手动展示和后端选择均应继续可用。

#### Scenario: 指定桌面专用用例与静默套件冲突

- **WHEN** 请求未知套件、静默套件的桌面专用用例，或在静默套件中显式要求展示窗口
- **THEN** tester 在启动测试前以非零退出并解释冲突

#### Scenario: 发现并定向运行

- **WHEN** 开发者查看可用测试，然后选择桌面或静默套件中一个适用的名字
- **THEN** 能查到其套件归属，运行报告仅含指定用例，返回值反映该次执行结果
