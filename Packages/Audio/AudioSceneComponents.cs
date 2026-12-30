using Scripting.Managed.Assets;
using Scripting.Managed.Scene;

namespace Cascaded.Audio;

[SceneComponent("audio.listener")]
public struct AudioListenerComponent
{
    public const string ComponentId = "audio.listener";
    public bool Active = true;
    public float MasterGain = 1.0f;
    public AudioListenerComponent() { }
}

[SceneComponent("audio.source")]
public struct AudioSourceComponent
{
    public const string ComponentId = "audio.source";
    public AssetRef<SoundCueAsset> Cue;
    public string FallbackClipPath = string.Empty;
    public bool PlayOnStart = false;
    public bool Loop = false;
    public float Volume = 1.0f;
    public float Pitch = 1.0f;
    public bool Spatial = true;
    public float MinDistance = 1.5f;
    public float MaxDistance = 35.0f;
    public AudioBus Bus = AudioBus.Sfx;
    public float Occlusion = 0.0f;
    public AudioSourceComponent() { }
}

public static class AudioSceneComponents
{
    public static void Register(SceneComponentRegistry registry)
    {
        System.ArgumentNullException.ThrowIfNull(registry);
        if (registry.Find(AudioListenerComponent.ComponentId) == null)
            global::Cascaded.Generated.Cascaded.Audio.SceneComponents.Register(registry);
        AudioAutoReimporter.Register();
    }
}
