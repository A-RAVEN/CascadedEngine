// Entities have persistent IDs. MeshRenderer uses inline positions or an imported mesh key.
using System;
using System.Collections.Generic;
using Scripting.Generated.Bindings.GraphicsBackend;

namespace Scripting.Managed.Scene
{
    /// <summary>场景：一个名字 + 一串实体。首切片不含父子层级 / 场景设置 / 相机。</summary>
    public sealed class Scene
    {
        internal volatile ScriptTaskScope Activation;
        public ScriptTaskScope Tasks => Activation ?? throw new InvalidOperationException("Scene has no active task scope.");
        public string Name = string.Empty;
        public List<Entity> Entities = new List<Entity>();

        public static Scene Create(string name)
        {
            return new Scene { Name = name ?? string.Empty };
        }

        /// <summary>新建一个实体（持久 uuid 身份 + 单位 Transform）并加入本场景，返回它。</summary>
        public Entity AddEntity(string name)
        {
            Entity entity = Entity.Create(name);
            Entities.Add(entity);
            return entity;
        }
    }

    /// <summary>
    /// 实体：持久身份 + 名字 + 必有 Transform + 可选 MeshRenderer。
    /// 不做通用组件容器（首切片只有这两个具体成分，见 design D1）。
    /// </summary>
    public sealed class Entity
    {
        public string Id = string.Empty;
        public string Name = string.Empty;
        public Transform Transform = Transform.Identity();
        public MeshRenderer MeshRenderer;

        /// <summary>新建实体：id 是创建时生成的小写 uuid 字符串（"D" 格式，带连字符）。</summary>
        public static Entity Create(string name)
        {
            return new Entity
            {
                Id = Guid.NewGuid().ToString("D"),
                Name = name ?? string.Empty,
                Transform = Transform.Identity(),
            };
        }
    }

    /// <summary>
    /// 变换：三个 float3。Rotation 是欧拉角（弧度），首切片只序列化、渲染暂不施加（design D6）。
    /// </summary>
    public sealed class Transform
    {
        public float3 Position;
        public float3 Rotation;
        public float3 Scale;

        /// <summary>单位变换：位置零、旋转零、缩放 1。</summary>
        public static Transform Identity()
        {
            return new Transform
            {
                Position = SceneValues.Vec(0.0f, 0.0f, 0.0f),
                Rotation = SceneValues.Vec(0.0f, 0.0f, 0.0f),
                Scale = SceneValues.Vec(1.0f, 1.0f, 1.0f),
            };
        }
    }

    /// <summary>
    /// 网格渲染成分：着色器路径、着色以及内联顶点或网格资源路径。
    /// 资源只按**名字**持久化（design D4）：这里没有任何句柄字段 —— 句柄是进程内代际值，不可持久化。
    /// </summary>
    public sealed class MeshRenderer
    {
        /// <summary>内联三角形的顶点数。</summary>
        public const int VertexCount = 3;

        /// <summary>每个顶点 3 个分量（x / y / z）。顶点色由 <see cref="Color"/> 统一给。</summary>
        public const int ComponentsPerVertex = 3;

        /// <summary>内联顶点的 float 个数：3 顶点 × 3 分量。</summary>
        public const int VertexFloatCount = VertexCount * ComponentsPerVertex;

        public string ShaderPath = string.Empty;
        public float3 Color;
        public float[] Vertices = DefaultTriangle();
        /// <summary>资源根相对路径。使用内联 Vertices 时为 null。</summary>
        public string MeshPath;
        private static readonly char[] InvalidPathChars = System.IO.Path.GetInvalidFileNameChars();

        public static MeshRenderer FromMesh(string shaderPath, float3 color, string meshPath)
        {
            if (!ValidMeshPath(meshPath))
                throw new ArgumentException("Expected a resource-relative mesh path.", nameof(meshPath));
            return new MeshRenderer { ShaderPath = shaderPath, Color = color, MeshPath = meshPath, Vertices = null };
        }

        internal static bool ValidMeshPath(string path)
        {
            if (string.IsNullOrWhiteSpace(path) || System.IO.Path.IsPathRooted(path)) return false;
            int depth = 0;
            foreach (string part in path.Replace('\\', '/').Split('/'))
            {
                if (part == "." || part.Length == 0) continue;
                if (part == "..")
                {
                    if (--depth < 0) return false;
                }
                else
                {
                    if (part.IndexOfAny(InvalidPathChars) >= 0 ||
                        part.EndsWith('.') || part.EndsWith(' ')) return false;
                    ++depth;
                }
            }
            return depth > 0;
        }

        internal string GeometryError()
        {
            if (MeshPath != null)
            {
                if (Vertices != null) return "meshPath and vertices are mutually exclusive";
                return ValidMeshPath(MeshPath) ? null : "invalid resource-relative meshPath";
            }
            return Vertices?.Length == VertexFloatCount ? null : "vertices must contain nine position components";
        }

        public static MeshRenderer Create(string shaderPath, float3 color)
        {
            return new MeshRenderer
            {
                ShaderPath = shaderPath ?? string.Empty,
                Color = color,
                Vertices = DefaultTriangle(),
            };
        }

        /// <summary>
        /// 首切片的默认三角形局部坐标（与既有 `TestSimpleTriangle` 夹具同形）：
        /// (-0.25,-0.25,0) / (0.25,-0.25,0) / (0,0.5,0)。
        /// </summary>
        public static float[] DefaultTriangle()
        {
            return new[]
            {
                -0.25f, -0.25f, 0.0f,
                 0.25f, -0.25f, 0.0f,
                 0.00f,  0.50f, 0.0f,
            };
        }
    }

    /// <summary>
    /// 建 float3 的便捷入口：生成物里的 `float3` 是 struct，`new float3(...)` 没有三参数构造。
    /// 值都是普通 `public float` 字段（见 out/build/&lt;preset&gt;/codegen/bindings/graphics_backend__float3.Bindings.cs）。
    /// </summary>
    public static class SceneValues
    {
        public static float3 Vec(float x, float y, float z)
        {
            return new float3 { x = x, y = y, z = z };
        }
    }
}
