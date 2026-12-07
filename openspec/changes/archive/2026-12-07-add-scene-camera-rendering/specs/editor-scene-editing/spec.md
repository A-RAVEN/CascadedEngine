## ADDED Requirements

### Requirement: SceneView 具有独立的编辑器观察相机

SceneView MUST 能用自己的透视视图显示已打开的场景，并提供绕点旋转、平移和拉近拉远。无相机组件的 v1/v2 场景也 MUST 可导航。导航 MUST 保留编辑文档、选中 UUID、脏状态和游戏相机构图。

#### Scenario: 导航旧场景
- **WHEN** 打开已有的双网格场景，在 SceneView 内依次绕转、平移、拉近，并调整面板宽度
- **THEN** 最终合成的 SceneView MUST 显示对应的视角、位置与大小变化，宽高比变化时轮廓比例正确；场景源及已提交快照保持原值

#### Scenario: 编辑器与游戏采用不同视角
- **WHEN** 游戏按指定相机渲染一个已保存的 v3 场景，编辑器打开同键场景并绕转，随后再次用游戏相机绘制
- **THEN** SceneView 构图 MUST 改变，两次游戏视图的稳定样点 MUST 相同；编辑文档的相机 Transform、组件参数、选择、脏状态保持原值，预览 MUST 不触发游戏生命周期钩子

#### Scenario: 编辑器输入归属
- **WHEN** 光标在资产浏览器上滚动、在 Inspector 输入坐标或拖动 dock 页签
- **THEN** 对应面板 MUST 收到原有操作，观察相机位姿 MUST 保持原值；SceneView 内开始并在窗外释放的一次导航拖动 MUST 正常结束
