## Why

玩法作者新增一种结构化资源时，目前要手写字段读写、工厂以及 `AssetDatabase` 的类型分派。导入的模型即将需要一份可保存的显示配置，适合作为第一个完全由 C# 声明生成的真实资产。

## What Changes

- 在游戏项目的正常编译流程接入 Roslyn 增量源生成器。作者声明带稳定类型标识、格式版本的 partial 类型及数据成员，即可获得强类型读写方法、工厂和程序集登记表。
- 为结构化资产定义带类型标识和版本的 UTF-8 JSON 文件格式。运行时通过生成代码读写成员、按登记表解析类型。对无法生成的成员在构建时报告源码位置。
- 通过现有资产库完成创建、保存、释放与重新加载，用内容目录中的模型显示配置验收。用历史字节夹具验证网格和贴图专用格式的兼容性。

## Capabilities

### New Capabilities

- `generated-csharp-asset-codecs` 定义作者契约、生成产物、错误诊断、程序集登记和真实游戏资源验收。

### Modified Capabilities

- `csharp-asset-layer` 将现有二进制格式要求明确限定在 Mesh 和 Texture2D，并规定结构化资产的格式分派、版本与损坏错误语义。

## Non-goals

场景 JSON 的迁移、把 OBJ 网格画进场景、自动版本迁移、任意多态对象图和原生 IResource 的反向 Deserialize 另行规划。

## Impact

涉及 游戏工程 `Scripting/Game/Cascaded.Game.csproj`、Scripting.Managed 资产库、编译期分析器和 CAResources 游戏内容。复用现有资源注册表与 SerializeAll 落盘链路。Roadmap 将本批排在持久网格引用之前。
