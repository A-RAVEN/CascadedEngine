using System.Numerics;
using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace Cascaded.Animation;

/// <summary>
/// 蒙皮网格渲染组件（ANIM-02 D1）：使用标准 AssetRef 双写引用绑定网格与骨架资产，
/// 导出冻结路径与 PKG-02 裁剪原生兼容，零 C++ 绑定锁变更。
/// </summary>
[SceneComponent("cascaded.animation.skinned_mesh_renderer", Version = 1)]
public struct SkinnedMeshRenderer
{
    public const string ComponentId = "cascaded.animation.skinned_mesh_renderer";

    public AssetRef<Mesh> Mesh;
    public AssetRef<Skeleton> Skeleton;
    public Vector3 TintColor;
    public bool CastShadows;

    public SkinnedMeshRenderer()
    {
        Mesh = default;
        Skeleton = default;
        TintColor = Vector3.One;
        CastShadows = true;
    }
}

/// <summary>
/// 骨骼动画播放器组件（ANIM-02 D1）：声明目标骨架与默认剪辑及播放参数。
/// </summary>
[SceneComponent("cascaded.animation.animator", Version = 1)]
public struct Animator
{
    public const string ComponentId = "cascaded.animation.animator";

    public AssetRef<Skeleton> Skeleton;
    public AssetRef<AnimationClip> DefaultClip;
    public float Speed;
    public bool Loop;
    public bool PlayOnStart;

    public Animator()
    {
        Skeleton = default;
        DefaultClip = default;
        Speed = 1.0f;
        Loop = true;
        PlayOnStart = true;
    }
}

public static class AnimationSceneComponents
{
    public static void Register(SceneComponentRegistry registry)
    {
        System.ArgumentNullException.ThrowIfNull(registry);
        if (registry.Find(SkinnedMeshRenderer.ComponentId) == null)
            global::Cascaded.Generated.Cascaded.Animation.SceneComponents.Register(registry);
    }
}
