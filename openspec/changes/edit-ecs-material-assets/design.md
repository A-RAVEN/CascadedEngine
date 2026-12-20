## Context

工程已有强类型数据资产、文档管理和场景投影。用户需要在同一编辑器完成创建 Gold.mat、拖给两个实体、调整参数和保存重开。

## Goals / Non-Goals

材质资产为普通项目数据，管线用组件类型筛选。项目保留内联材质和无材质资产的旧场景路径。

## Decisions

1. 工程声明 StandardMaterial 和 FoliageMaterial，共用 .mat，类型 ID 分别为 material.standard 和 material.foliage。Gold.mat 示例为 {"type":"material.standard","version":1,"data":{"Albedo":[1,0.76,0.33,1],"Metallic":1,"Roughness":0.2,"AlbedoMap":null}}。菜单、颜色、数值范围和纹理引用均使用通用声明，不从 Slang 推断字段。
2. 项目场景记录用 AssetRef<StandardMaterial> 或 AssetRef<FoliageMaterial> 保存选择。通过公开编辑扩展在选中实体的 Inspector 接受拖放或选择。换类先准备并验证，再原子替换旧记录和投影。两个互斥记录冲突时诊断并跳过。运行时只挂 AssetHandle<T>，直接 Read<Transform, Geometry, AssetHandle<T>>，不再附加重复身份。另有可选 Tint。
3. 共享参数发布增加资产修订号，工程在下次有效绘制更新相关参数，即使场景修订号未变化也生效。位姿、局部覆盖、Shader、Pass 和绑定策略由工程决定。失效引用报告实体、路径和原因，不能套用另一资产。沿用 GPUGraph 所有权和 Shader CodeGen。
4. 资产和场景分别保存。试玩使用当前有效资产与场景的独立快照，游戏侧写入不改变编辑数据，停止恢复。脚本成功换代重新准备句柄。预览球可由工程另行提供，缺省不影响编辑。

## 工程声明示例

以下为目标写法。属性和引用能力分别由 ASSET-01～03 提供。两个类都可声明相同的扩展名，场景组件只引用其中选定的一类。

```csharp
[AssetType("material.standard", Extension = ".mat")]
[CreateAssetMenu("Material/Standard")]
public sealed partial class StandardMaterial
{
    [Color] public Vector4 Albedo = Vector4.One;
    [Range(0, 1)] public float Metallic;
    [Range(0, 1)] public float Roughness = 0.5f;
    public AssetRef<Texture2D> AlbedoMap;
}

[AssetType("material.foliage", Extension = ".mat")]
[CreateAssetMenu("Material/Foliage")]
public sealed partial class FoliageMaterial
{
    [Color] public Vector4 Albedo = Vector4.One;
    public float WindStrength;
}
```

## Risks / Trade-offs

只检查序列化无法发现画面缓存失效。两处共享、独立材质和局部覆盖各占固定区域，核对像素、文档值和磁盘文件。旧路径和换类失败都保留对照。
