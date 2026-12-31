using Scripting.Managed.Scene;

namespace Scripting.Managed.Editor;

/// <summary>
/// Optional project policy for the editor's Add Mesh action.
/// Lives in the pure Runtime assembly (keeping its original namespace) so user GameScripts.dll
/// can implement it without referencing Scripting.Editor.dll.
/// </summary>
public interface IMeshAuthoring
{
    MeshRenderer CreateMesh(string assetKey);
}
