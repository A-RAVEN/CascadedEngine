## MODIFIED Requirements

### Requirement: 游戏脚本读取已路由的动作快照

游戏会话 MUST 在每次模拟更新开始时发布一次本地玩家的不可变动作快照，通过更新上下文 `update.Input`（兼容既有 `PlayerInputSnapshot`）与 `update.Actions`（声明式 `InputActionSnapshot`）同时提供给 C# 玩法，区分按下、持有、释放及 1D/2D 合成轴。同次更新的所有读取者 MUST 看到相同序号、映射修订号与边沿。快照序号与动作状态 MUST 独立于活动场景，失去游戏输入目标时 MUST 取消正在持有的动作（两套视图均同步补发 `Released`）。worker MUST 能保留并读取收到的快照且无需访问原生窗口。

#### Scenario: 按住 W 切换场景

- **WHEN** 游戏窗口持续拥有输入焦点，玩家按住 W，依次卸载场景 A、经过一次无活动场景的模拟更新、加载场景 B，随后松开 W
- **THEN** 首次按下只报告一次 `Pressed`；过渡更新和 B 的首次更新均为 `Held` 且两个边沿均为假；松开只报告一次 `Released`。整个过程中模拟更新序号逐次递增，`update.Input` 与 `update.Actions` 边沿完全一致

#### Scenario: 多个脚本读取同次短按

- **WHEN** W 在两次模拟更新之间按下并释放，两个游戏脚本在下一次更新中先后读取 `update.Input` 与 `update.Actions`
- **THEN** 两者均读到同一更新序号，`Pressed` 和 `Released` 均为真，`Held` 为假；再次读取结果一致

#### Scenario: 游戏窗口与编辑器争用同一键

- **WHEN** 独立游戏中短按绑定键 W；在游戏与编辑器共存时分别在游戏窗口、编辑器搜索框按 W；另一次在游戏按住 W 时切到编辑器，再按住原键切回
- **THEN** 同次更新内的短按同时出现按下和释放且最终未持有；得到焦点的游戏窗口能驱动动作，搜索框只输入文本；游戏失焦后动作结束，重新聚焦后直到新的按下才激活

#### Scenario: 延后读取上一更新

- **WHEN** C# 场景任务保留按下时的 `update.Input` 与 `update.Actions` 快照，下一次模拟更新处理释放后任务再读旧快照
- **THEN** 旧快照仍为原更新序号和按下状态，新快照显示释放；两次读取均无需访问原生窗口
