## MODIFIED Requirements

### Requirement: 场景文档与编辑态预览

ImGui 编辑器 MUST 能通过可见操作选取项目内容根中的场景条目，按其资源键经 AssetDatabase 加载 SceneAsset，实例化为编辑文档；SceneView 调用工程登记的预览入口。双面片像素用例须显式装入 3D 示例，未登记管线时文档仍可打开、编辑和保存。编辑预览 MUST 独立于游戏 Start/Update 生命周期。

#### Scenario: 打开已有场景并调整视图尺寸

- **WHEN** 在显式配置的 3D 示例中打开引用已导入双面片网格的场景，并改变 SceneView 内容区大小
- **THEN** Vulkan 与 D3D12 的实际视图均显示按实体 Position、Scale、Color 绘制的两个面，内部样点与轮廓外对照点匹配预期，纹理适配有效尺寸，场景绘制的呈现数为零

#### Scenario: 空场景与失败的打开操作

- **WHEN** 在以文档网格为唯一绘制来源的 3D 示例中关闭当前文档或打开空场景
- **THEN** 视图清为背景，Inspector 清空选择；再尝试打开损坏的场景时，错误可见且当前文档状态保持完整

### Requirement: 通过所选源资产创建和编辑网格实体

以下网格编辑及显示用例 MUST 显式使用 3D 示例工程。

用户 MUST 能从可见资产行添加已导入网格，每次成功创建独立 UUID 的实体，立即选中并绘制。Hierarchy MUST 列出实体并标记当前选择。Inspector MUST 显示所选实体与 Position 三轴，支持提交有限数值。

#### Scenario: 两个实体引用同一产物

- **WHEN** 将同一个 OBJ 添加两次，在 Hierarchy 选中其中一个实体，然后通过 Inspector 修改 X、Y、Z
- **THEN** 两实体引用同一合法产物键、UUID 不同，仅所选实体的位置变化；移动前后 SceneView 原位置、目标位置和背景的像素与预期相符

#### Scenario: 输入或产物无效

- **WHEN** OBJ 产物缺失、不可解析、请求路径越出项目根，或 Position 输入非法
- **THEN** 操作给出可见错误，已有实体、选择和已提交的变换保持完整，失败添加不会留下半成品实体

### Requirement: 3D 示例为 SceneView 提供独立观察相机

显式选择的 3D 示例 MUST 提供以下观察相机及导航行为。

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

### Requirement: 保存关闭并重新打开编辑文档

显式保存 MUST 按当前场景资源键提交编辑实例的新快照，通过 SceneCodec 生成兼容当前格式的文件，保留实体 UUID、资源根相对 meshPath、Position 及其余已有字段。有效修改使文档进入未保存状态，成功保存后清除此状态。

#### Scenario: 从持久化文件重建场景

- **WHEN** 保存移动后的实体，关闭文档释放与其关联的工程预览状态，再从资产树打开同一文件
- **THEN** 编辑器和游戏分别按同一键经资产库重载后，均读得相同 UUID、网格资源键和三轴位置；重新选中该实体后 Inspector 数值与保存时一致；装入 3D 示例时，双后端的实际视图也匹配保存时状态

#### Scenario: 保存失败或尝试离开未保存文档

- **WHEN** 保存失败，或用户尝试关闭、替换含未保存修改的文档
- **THEN** 写入失败保留原文件和可重试的修改；离开未保存文档前可选择保存、显式放弃或留在当前文档

## RENAMED Requirements

- FROM: `### Requirement: SceneView 具有独立的编辑器观察相机`
- TO: `### Requirement: 3D 示例为 SceneView 提供独立观察相机`
