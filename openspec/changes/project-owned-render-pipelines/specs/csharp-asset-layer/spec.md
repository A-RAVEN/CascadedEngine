## MODIFIED Requirements

### Requirement: C# 资产类型必须继承反向基类并持字节数据

贴图资源 `Texture2D` 与网格资源 `Mesh` MUST 定义在 `Scripting/Managed/Assets/`，继承生成的 `ResourceBase`，持字节数据与标量元数据（贴图：宽 / 高 / 格式 / 像素字节；网格：顶点字节 / 索引字节 / 顶点数 / 索引数）。既有 CAMH v1 网格载荷的顶点布局 MUST 为位置 float3 偏移 0 + 颜色 float3 偏移 12、步长 24。该约定由资产格式定义，工程可为 GPU 缓冲选择自己的布局。`override byte[] Serialize()` MUST 返回自定义格式字节；抽象方法数 MUST 与被绑定虚方法数对齐（本批只有 Serialize）。对应工厂 MUST 继承 `ResourceFactoryBase`。

#### Scenario: 写盘字节被原生侧钉死对照

- **WHEN** C# 造 Texture2D 与 Mesh 填写死数据，经门面 SerializeAll 落盘，C++ 侧读文件
- **THEN** 两文件 MUST 以各自魔数（`CATX` / `CAMH`）开头、formatVersion=1，元数据与载荷字节 MUST 与写死期望逐字节相同；期望值 MUST 写死在 C++ 侧，不从被测物推导

#### Scenario: 反向基类抽象数对齐

- **WHEN** 检查生成的 `ResourceBase` 与两个资产类型的 override
- **THEN** `ResourceBase` 抽象方法 MUST 只有 `Serialize`（Deserialize 排除保持）；两资产类型 MUST 各实现它；`IResource.h` 的 `CA_BIND_SKIP(Deserialize, …)` MUST 仍在（逐字 grep 命中）
