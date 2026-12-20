## Context

GeneratedAssetCodec 已按 type、version 和 data 读写 JSON。资产树从 CAResources 枚举源文件，AssetDatabase.Load 默认从登记表资源根取产物。只创建一侧会使浏览和运行看到不同内容。

## Goals / Non-Goals

让项目只写声明就能在目录菜单创建资产，沿用原生成器、工厂和浏览协议。禁止根据文件名猜类型或开放任意文件写入。

## Decisions

1. 拟在 AssetType 上加可选 Extension，另用 CreateAssetMenu 指定菜单路径与可选图标键。例为 [AssetType("material.standard", Extension = ".mat")]、[CreateAssetMenu("Material/Standard")]。另一类型可声明 Material/Foliage。生成清单按稳定类型 ID 区分同后缀项，构建时检查非法后缀、重复菜单和保留格式冲突，跨包冲突在版本发布前诊断。未声明的类型照常读写。
2. 浏览器按当前宿主提供的描述展示菜单、图标与类别。保留列表 path/kind 和详情提供者，经新增的 asset-authoring 命令查询目录、创建、通知选择。菜单带版本，旧选择和迟到响应不得覆盖新目标。协议先改 PROTOCOL.md，再同步两端和协议测试。
3. 宿主只接受当前工程的相对目录、叶名和活跃声明 ID。扩展名由声明提供。拒绝根外、链接、重名、保留设备名、已有产物或已登记键。由生成工厂构造默认对象并验证编码，使用资产层的受控单项操作，先暂存再独占提交源与产物，同根去重，最后发布登记。失败撤销本次新建，禁止调用 SaveAll。
4. 打开已有内容按文件头选生成描述，选择仅向 Inspector 交接目标，不得替换现有脏数据。旧 JSON 继续按原接口读取。未知版本或后缀不匹配给出路径和原因，禁止写回。

## Risks / Trade-offs

两个目录之间无法依靠一次改名实现原子性。对正常 IO 异常逐项回滚并报告恢复错误，保留恢复文件。独立工作目录核对第二目标写失败以及登记失败后的原状态。
