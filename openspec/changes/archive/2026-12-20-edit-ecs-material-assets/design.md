## Context

工程已有强类型数据资产、文档管理和场景投影。用户需要在同一编辑器完成创建 Gold.mat、拖给两个实体、调整参数和保存重开。

## Goals / Non-Goals

材质资产为普通项目数据，管线用组件类型筛选。项目保留内联材质和无材质资产的旧场景路径。

## Decisions

1. 工程声明 StandardMaterial 和 FoliageMaterial，共用 .mat，类型 ID 分别为 material.standard 和 material.foliage。Gold.mat 示例为 {"type":"material.standard","version":1,"data":{"Albedo":[1,0.76,0.33,1],"Metallic":1,"Roughness":0.2,"AlbedoMap":null}}。菜单、颜色、数值范围和纹理引用均使用通用声明，不从 Slang 推断字段。
2. 项目场景记录用 AssetRef<StandardMaterial> 或 AssetRef<FoliageMaterial> 保存选择。通过公开编辑扩展在选中实体的 Inspector 接受拖放或选择。换类先准备并验证，再原子替换旧记录和投影。两个互斥记录冲突时诊断并跳过。运行时只挂 AssetHandle<T>，直接 Read<Pose, Geometry, AssetHandle<T>>，不再附加重复身份。另有可选 Tint。
3. 共享参数发布增加资产修订号，工程在下次有效绘制更新相关参数，即使场景修订号未变化也生效。位姿、局部覆盖、Shader、Pass 和绑定策略由工程决定。失效引用报告实体、路径和原因，不能套用另一资产。沿用 GPUGraph 所有权和 Shader CodeGen。
4. 资产和场景分别保存。试玩使用当前有效资产与场景的独立快照，游戏侧写入不改变编辑数据，停止恢复。脚本成功换代重新准备句柄。预览球可由工程另行提供，缺省不影响编辑。

## 工程声明示例

以下为目标写法。属性和引用能力分别由 ASSET-01～03 提供。两个类都可声明相同的扩展名，场景组件只引用其中选定的一类。

```csharp
[AssetType("material.standard", Extension = ".mat")]
[CreateAssetMenu("Material/Standard", Icon = "M")]
public sealed partial class StandardMaterial
{
    [Color] public Vector4 Albedo = Vector4.One;
    [Range(0, 1)] public float Metallic;
    [Range(0, 1)] public float Roughness = 0.5f;
    public AssetRef<Texture2D> AlbedoMap;
}

[AssetType("material.foliage", Extension = ".mat")]
[CreateAssetMenu("Material/Foliage", Icon = "F")]
public sealed partial class FoliageMaterial
{
    [Color] public Vector4 Albedo = new(0, 1, 1, 1);
    public float WindStrength;
}
```

## Risks / Trade-offs

只检查序列化无法发现画面缓存失效。两处共享、独立材质和局部覆盖各占固定区域，核对像素、文档值和磁盘文件。旧路径和换类失败都保留对照。

## 绑定和校验边界

- MeshEcs=true 工程使用生成的两种单字段场景组件及现有 mesh.tint。项目按生成类型声明互斥引用组，Inspector 提供两个有明确类型的选择和释放目标，通用添加菜单不得绕过。错投和无产物保留旧记录。目标通过源、产物、当前登记、类型化句柄检验后，场景所有者一次替换整组，保留其它字段和 Tint。互斥冲突跳过，显示实体、键和原因，可清除再选择。未知版本只读。
- 场景所有者把未持久化的内容根随快照传给工程。新增记录和换代时先准备引用再查询，不在 ECS 查询内做文件 I/O。不逐帧读盘。实际登记失效立即停止使用，不自动重绑。浏览器刷新是外部源文件变化的显式检测点，验证源及产物，即使登记仍然存在。失效后用户清空再选或重开文档。没有可绘项时仍清屏。
- Acquire 和 TryResolve 仍指向原登记。资产所有者按明确请求用生成编解码复制域中当前可见值。项目玩法会话按句柄共享副本，退役清空。不靠修改登记后再回滚实现隔离。只用 Albedo.rgb 和 Tint.Color 逐分量相乘演示参数路由。标量和纹理引用需实测编辑保存，当前示例不实现 PBR 或纹理采样。

## 可重复验收

1. 仓库根在 out/build/x64-relWithDebugInfo 上构建后分别运行 python -B Tools/check_mesh_materials.py --backend vulkan 与 --backend d3d12。沿用 Mesh3D 实际工程与 TestEditorAgentControl --headless 3，独立目录、限时运行，逐阶段对照编辑器读数、PNG、实际 ECS 句柄查询和绘制参数、双文件及报告。复跑 python -B Tools/check_mesh_views.py --backend vulkan 及 python -B Tools/check_render_gallery.py。保留 MAT-04 原断言。build.bat --with-tracy --offline-fetch --no-configure --render-fixtures 退出成功且有 BUILD SUCCESSFUL。
2. 同一 Shader 和几何，固定 1、2、3、4 四个 UUID，X 分别为 −0.75、−0.25、0.25、0.75。CEF 创建 Gold、另一个独立标准资产和植被。Inspector 指针分别把 Gold 拖到 1、2，3 使用独立标准资产，4 内联绿色。验证把植被错投标准槽、缺产物换类不改原值，明确选择植被挂到 1，保存重开只查到植被，再切回标准。另验失效、两类冲突、原因和显式修复。所有有效阶段都对照直接查询 UUID 多重集、键与独立色值，区分空引用、未挂载及非空失效。
3. 标准缺省白，植被缺省青。保存干净场景后，改 Gold 的绿色通道为 0 得品红，撤销白、重做品红，3 白、4 绿不变。增加、编辑、移除和再加 1 的 Tint（令蓝通道为 0），品红变红，仅改局部。不把文档代次当修订。按 ContentRevision 和脚本实际绘制读数检查发布后首个有效绘制，延迟截图只补充像素证据。按固定边界和 Game 单位投影核对中心 3×3，RGBA8 RGB 通道容差 2。引用编辑实用已导入 PNG，范围实际改值。
4. 场景和资产同时未保存时开始试玩，首个 Game 绘制验证当前值，随后把玩法共享副本改为青色并验证 1 绿、2 青，预览、对照、历史和磁盘不变。停止后原编辑值继续，兼容脚本换代确认原域失效、新域重取。资产和场景各自保存时另一文件不写，关闭再开核对实际文件与显示。演示采用网页内操作步骤和独立示例。
