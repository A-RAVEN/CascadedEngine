## Context

现有 Mesh 和 Texture2D 各自实现 ResourceBase.Serialize 及 Parse。AssetDatabase 按魔数分派、解析成功后创建代理再填数据。其资源工厂从共享 FIFO 交回新建对象。Cascaded.Game.csproj 编译 CAResources 下的源码并引用引擎程序集，适合把生成结果直接编进 GameScripts.dll。

## Goals / Non-Goals

首次交付覆盖普通结构化数据的自动读写与登记。作者以一个标记和数据声明接入，例如：

```csharp
[AssetType("game.model-display", Version = 1)]
public sealed partial class ModelDisplay
{
    public string MeshPath { get; set; } = "";
    public float Scale { get; set; } = 1f;
    public bool Visible { get; set; } = true;
}
```

这里的 MeshPath 是资产库相对路径。引用解析、网格绘制和跨版本迁移属于后续工作。

游戏侧可通过以下入口完成磁盘往返：

```csharp
var assets = AssetDatabase.Current;
var display = (ModelDisplay)assets.Create("game.model-display", "Models/tree.display");
display.MeshPath = "Models/tree.mesh";
assets.SaveAll();
assets.Registry.ReleaseResource("Models/tree.display");
var loaded = (ModelDisplay)assets.Load("Models/tree.display");
```

只处理独立数据时可调用 `display.Serialize()` 取得 UTF-8 字节，用 `GeneratedAssetCodec.Decode(bytes, sourcePath)` 读取，结果为文件稳定 ID 对应的具体类型。游戏程序集根类型须提供 public 无参构造；普通嵌套数据类可使用可访问的无参构造。

## Decisions

1. **在编译器拿到完整 C# 类型信息时生成。** 将 Roslyn 增量生成器以 analyzer 项目引用接入游戏工程，编译期依赖留在构建侧。遍历标记根类型可达的声明，生成直接调用成员的 Read、Write、工厂和一次性登记代码。读写基于 Utf8JsonReader / Utf8JsonWriter，源代码可导出检查。自有生成器能在同一次编译中检查深层成员、输出双向代码并适配 ResourceBase 与工厂协议。
2. **明确首批成员契约。** 根类型为可构造的非泛型 partial class。取显式声明的公共可写实例字段和公共 get/set 属性，递归支持可构造的数据类、结构体、布尔值、整数、有限浮点数、字符串、枚举、一维数组和 List<T>。嵌套值无需单独登记资源 ID。读写支持引用值 null、空集合及元素顺序。对公开但无法往返的数据成员、递归数据类型、隐式多态及委托给出源码诊断；静态成员、方法和引擎代理基类成员不进入文件。专用编解码器继续负责具有既定字节布局的类型。
3. **限定磁盘契约。** UTF-8 JSON 顶层对象含 `type`、正整数 `version` 和 `data`，成员名大小写敏感，成员顺序不参与识别。标识独立于 CLR 类型名。枚举保存底层整数。缺少约定成员、重复键、字段类型错误、未知类型、版本不符及尾随垃圾均产生含路径和原因的 AssetFormatException。首版使用严格的同版本结构，修改持久成员集合或重命名成员需提升格式版本；以后的显式迁移可按类型增加。重命名 CLR 类并保留 ID、版本和成员时仍可读旧文件。
4. **分开登记类型描述和接入原生工厂。** 游戏程序集生成一个模块初始化入口，向托管目录提交包含稳定 ID、读写委托、工厂构造器的静态描述。本阶段无需原生表可用。宿主取得有效 registry 和反向绑定后，为该 registry 安装工厂并给游戏代码提供资产库入口。按 registry 生命周期去重，保活所有权复用现有反向绑定。登记冲突在覆盖任何已有描述前报告。引擎加载 IGameScript 时已有的反射发现有独立用途，资产目录与编解码调用链均直接使用生成的入口。
5. **复用已有资产操作。** 生成的 partial 为根类型接入 ResourceBase，Serialize 调生成的 Writer。Load 先路由 CATX、CAMH 或 JSON 信封，生成的 Reader 把全部数据读入独立载荷，然后经 CreateResource 和生成的填充逻辑接入资产库。类型选择集中在生成的表中；每种新的游戏资产无需引擎分支。纯读写只依赖所给输入，可在任意 worker 上对独立数据运行。注册表操作沿用现有代理访问规则，避免并发消费共享 FIFO。

### 实现与验收补记

游戏代码通过 `AssetDatabase.Current` 访问宿主。生成描述在模块初始化时登记，原生工厂在该类型首次 Create 或 Load 时安装。Reader 在独立的新对象上完整解析；同步工厂回调直接接收这个对象，因此属性 setter 只执行一次。CATX 和 CAMH 延续原有的解析与工厂填充方式。

较短 JSON 覆盖同一路径的验收暴露出缓存写流保留旧尾部。SerializeAll 现在请求整文件替换，写批在第一次提交时持有该路径的写锁并截断文件，后续提交继续按偏移写入。

## Risks / Trade-offs

- 动态游戏程序集可能先于原生门面就绪。集成用例通过真实宿主加载 GameScripts.dll，在正常游戏入口取得可用资产库，验证一次注册和重复访问；模块初始化仅登记托管描述。
- 读写代码可能同时犯同一个错误。用人工编写的文件验证 Reader，另用独立 JSON 读取器核对 Writer 的字段和值，再做真实磁盘往返。
- 同版本增删字段会造成误读。固定版本、成员规则和负例；旧网格和贴图文件另用与被测实现无关的历史字节验证。

## Migration Plan

运行既有 CATX/CAMH 和脚本宿主验收，随后加入模型显示配置作为第一种新格式资产。已有二进制资产可继续交给各自的编解码器。回退生成器接入只影响本批新增的 JSON 资产。
