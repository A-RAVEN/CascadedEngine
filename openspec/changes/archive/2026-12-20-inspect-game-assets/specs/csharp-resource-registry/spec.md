## MODIFIED Requirements

### Requirement: 路径查询与全量落盘必须可用

门面 `GetResourceRootPath` / `GetResourceFullPath` MUST 返回注册表当前根路径与拼接结果（与 C++ 直调读数一致）；`SerializeAll` MUST 对默认登记无条件全量落盘，唯一例外是所有者按实际登记代次显式接管持久化期间 MUST 跳过该登记，归还后 MUST 恢复全量写回，落盘字节 MUST 等于 C# `Serialize()` 返回的字节。

#### Scenario: 全路径与根路径一致

- **WHEN** C++ 侧设定根路径后，C# 调 `GetResourceRootPath` 与 `GetResourceFullPath("a/b.tex")`
- **THEN** 两读数 MUST 与 C++ 直调 `ResourceManagingSystem` 的结果逐字相同

#### Scenario: 落盘字节等于 Serialize 返回

- **WHEN** 普通 C# 资源填好数据后调 `SerializeAll`，C++ 侧读对应文件
- **THEN** 文件字节 MUST 与该资源 `Serialize()` 返回的字节逐字节相同（期望值写死对照，不从被测物推导）

#### Scenario: 按登记代次接管持久化

- **WHEN** 已接管登记的值处于预览状态，调用批量写回，再归还该登记并修改内容、重新调用批量写回
- **THEN** 第一次 MUST 保留该登记的磁盘字节并写出普通登记，第二次 MUST 写出两者；不得凭已过期代次修改新登记的写回策略
