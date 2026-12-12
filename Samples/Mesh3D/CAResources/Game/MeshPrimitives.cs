using Scripting.Generated.Bindings.GraphicsBackend;
using Scripting.Managed.Scene;

namespace Cascaded.Samples.Mesh3D;

public static class MeshPrimitives
{
    public static MeshRenderer Triangle(string shaderPath, float3 color) => new()
    {
        ShaderPath = shaderPath,
        Color = color,
        Vertices = new[] { -.25f, -.25f, 0f, .25f, -.25f, 0f, 0f, .5f, 0f }
    };
}
