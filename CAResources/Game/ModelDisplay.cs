using System.Collections.Generic;
using Scripting.Managed.Assets;

namespace CascadedGame;

public enum DisplayMode : byte { Solid, Wireframe }

public struct DisplayVariant
{
    public DisplayMode Mode;
    public float Scale { get; set; }
}

[AssetType("game.model-display", Version = 1, Extension = ".asset")]
public sealed partial class ModelDisplay
{
    public string MeshPath { get; set; } = "";
    public bool Visible { get; set; } = true;
    public DisplayVariant[] Variants = System.Array.Empty<DisplayVariant>();
    public List<string> Tags { get; set; } = new();
}
