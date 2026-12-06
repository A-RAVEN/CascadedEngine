## MODIFIED Requirements

### Requirement: 资产格式必须带版本且损坏显式失败

Texture2D 与 Mesh 的 CATX/CAMH v1 格式 MUST 含原有魔数与 formatVersion=1，小端逐字段顺序写。解析 MUST 校验魔数、版本、长度边界；魔数不符 / 版本不是 1 / 长度越界 / 文件缺失 MUST 抛 `AssetFormatException`，消息 MUST 点名路径与原因，MUST NOT 静默返回空对象或把垃圾灌进资产。

#### Scenario: 版本字节被改时加载点名失败

- **WHEN** 把合法资产文件的版本字节改成 2 后调 `AssetDatabase.Load`
- **THEN** MUST 抛 `AssetFormatException`，文本 MUST 含路径与版本不符原因；注册表**旧条目 MUST 仍在**（解析失败发生在释放之前，旧资产 MUST NOT 被销毁）

#### Scenario: 截短文件被边界拒绝

- **WHEN** 把资产文件截短到载荷长度字段声明的一半后加载
- **THEN** MUST 抛异常点名越界；MUST NOT 读出部分数据当成功

#### Scenario: 缺失文件不静默

- **WHEN** 对磁盘上不存在的路径调 `Load`
- **THEN** MUST 抛 `AssetFormatException` 点名路径（包装底层 IO 异常，MUST NOT 裸抛 `FileNotFoundException`——异常类型本身是判据）；MUST NOT 注册空资源；该路径若有旧条目 MUST 仍在

#### Scenario: 兼容已有网格与贴图文件

- **WHEN** 加载固定的历史 CAMH、CATX v1 字节并保存相同数据
- **THEN** 两种文件 MUST 经专用编解码器处理，读回值与预期一致，重新写出的字节与历史夹具完全相同。

#### Scenario: 同路径以较短的完整资产覆盖旧内容

- **WHEN** 通过 SaveAll 将包含长标签的配置落盘，再将该标签缩短并再次保存
- **THEN** 文件 MUST 截止于新载荷末尾；释放内存中的资源后，Load MUST 从同一路径读回新的短标签。普通分段写批仍能按偏移更新已打开文件。

#### Scenario: 按稳定 ID 和版本读取结构化资产

- **WHEN** AssetDatabase.Load 收到带 type、version、data 的 UTF-8 JSON 资源文件
- **THEN** MUST 按稳定类型标识和版本使用已登记的生成代码。未知类型、未知版本、重复键、字段缺失或类型错误、截断及尾随垃圾 MUST 产生含路径和原因的 AssetFormatException；对同路径旧资源的释放 MUST 发生在文件成功解析之后。
