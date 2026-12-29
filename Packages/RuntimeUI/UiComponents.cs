using Scripting.Managed.Scene;

namespace Cascaded.RuntimeUI;

/// <summary>场景声明式挂载运行时 UI 文档（.rml）组件。</summary>
[SceneComponent("ui.document")]
public struct UiDocumentComponent
{
    public const string ComponentId = "ui.document";
    public string DocumentPath = string.Empty;
    public bool VisibleOnStart = true;
    public bool BlockGameplayInput = false;
    public int SortOrder = 0;

    public UiDocumentComponent() { }
}

public static class UiSceneComponents
{
    public static void Register(SceneComponentRegistry registry)
    {
        System.ArgumentNullException.ThrowIfNull(registry);
        if (registry.Find(UiDocumentComponent.ComponentId) == null)
            global::Cascaded.Generated.Cascaded.RuntimeUI.SceneComponents.Register(registry);
    }
}
