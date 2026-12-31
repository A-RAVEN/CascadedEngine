// 场景文件编解码（csharp-scene-foundation 任务 1.2 / 1.3，design D2 / D3）。
//
// 技术选型（design D2）：System.Text.Json 的 Utf8JsonWriter（写）/ JsonDocument（读）**手写**，
// 逐字段显式读写与校验。
//   · **不用** CodeGen 给 C# 发射的 codec：它只服务跨 ABI 的 C++ 序列化块记录、`internal` 可见、
//     块头是类型 / 布局哈希而不是文件版本、反序列化单向；
//   · **不用** `JsonSerializer.Serialize(生成镜像)`：生成镜像是 public **字段**，STJ 默认不序列化字段，
//     直接序列化会得到空对象（调查实测陷阱）。
//
// 文件形状（formatVersion = 1）：
//   { "formatVersion": 1,
//     "scene": { "name": "...",
//                "entities": [ { "id": "<uuid 字符串>", "name": "...",
//                                "transform": { "position": [x,y,z], "rotation": [x,y,z], "scale": [x,y,z] },
//                                "meshRenderer": { "shaderPath": "...", "color": [r,g,b],
//                                                  "vertices": [9 个 float] } } ] } }
// `meshRenderer` 为 null 表示该实体没有渲染成分。
//
// 失败通道（design D3，沿用 io-error-channel 的教训）：
//   · 格式 / 结构问题一律抛 `SceneFormatException` 并点名具体字段，**不返回半个场景、
//     不静默补默认值**；
//   · 文件读写本身的失败（目录不存在 / 读不到 / 写不进）抛 `IOException`，消息里带路径名；
//   · **Load 只做格式 / 结构校验，不查资源存在性**（Load 是纯文件操作，没有后端入口）；
//     着色器路径是否登记由注册 / 渲染期校验（见 SceneRenderer，design D4）。
//
// 资源引用只按**名字**持久化：文件里没有任何句柄数值字段（design D4）。
using System;
using System.IO;
using System.Text.Json;
using System.Collections.Generic;
using Scripting.Generated.Bindings.GraphicsBackend;

namespace Scripting.Managed.Scene
{
    /// <summary>场景 JSON 编解码。所有字段显式读写；任何结构问题都抛 <see cref="SceneFormatException"/>。</summary>
    public static class SceneCodec
    {
        /// <summary>当前支持的文件版本（v5 新增可选 assetGuid / 渲染 GUID / 子场景实例关联，v1–v4 完全兼容）。</summary>
        public const int FormatVersion = 5;

        /// <summary>把场景写到 <paramref name="path"/>（UTF-8 JSON，缩进可读）。</summary>
        public static void Save(Scene scene, string path)
        {
            if (scene == null)
            {
                throw new ArgumentNullException(nameof(scene), "保存场景：场景对象不能为空");
            }
            if (string.IsNullOrEmpty(path))
            {
                throw new ArgumentException("保存场景：文件路径不能为空", nameof(path));
            }

            byte[] bytes = Encode(scene);

            try
            {
                File.WriteAllBytes(path, bytes);
            }
            catch (IOException ex)
            {
                throw new IOException($"保存场景失败：{path}（{ex.GetType().Name}: {ex.Message}）", ex);
            }
            catch (UnauthorizedAccessException ex)
            {
                throw new IOException($"保存场景失败：{path}（{ex.GetType().Name}: {ex.Message}）", ex);
            }
            catch (ArgumentException ex)
            {
                throw new IOException($"保存场景失败：{path}（路径非法：{ex.Message}）", ex);
            }
        }

        /// <summary>从 <paramref name="path"/> 读回场景。结构不合法就抛，不返回半个场景。</summary>
        public static Scene Load(string path)
        {
            if (string.IsNullOrEmpty(path))
            {
                throw new ArgumentException("加载场景：文件路径不能为空", nameof(path));
            }

            byte[] bytes;
            try
            {
                bytes = File.ReadAllBytes(path);
            }
            catch (IOException ex)
            {
                throw new IOException($"加载场景失败：{path}（{ex.GetType().Name}: {ex.Message}）", ex);
            }
            catch (UnauthorizedAccessException ex)
            {
                throw new IOException($"加载场景失败：{path}（{ex.GetType().Name}: {ex.Message}）", ex);
            }

            return Decode(bytes, path);
        }

        internal static byte[] Encode(Scene scene)
        {
            ArgumentNullException.ThrowIfNull(scene);
            using var stream = new MemoryStream();
            using (var writer = new Utf8JsonWriter(stream, new JsonWriterOptions { Indented = true }))
                WriteDocument(writer, scene);
            return stream.ToArray();
        }

        internal static Scene Decode(byte[] bytes, string path)
        {
            JsonDocument document;
            try
            {
                document = JsonDocument.Parse(bytes);
            }
            catch (JsonException ex)
            {
                throw new SceneFormatException($"场景文件解析失败：{path}（JSON 不完整或格式错：{ex.Message}）", ex);
            }
            using (document)
            {
                return ReadDocument(document.RootElement, path);
            }
        }

        /// <summary>单实体确定性 UTF-8 JSON 编码（按最新 v5 格式写出，供增量撤销/重做与实体复制使用，避免整场景序列化）。</summary>
        public static byte[] EncodeEntity(Entity entity)
        {
            if (entity == null)
                throw new ArgumentNullException(nameof(entity));
            using var buffer = new MemoryStream();
            using (var writer = new Utf8JsonWriter(buffer, new JsonWriterOptions { Indented = false }))
            {
                WriteEntity(writer, entity, extended: true);
            }
            return buffer.ToArray();
        }

        /// <summary>单实体 UTF-8 JSON 解码（与 EncodeEntity 对称，还原单个 Entity 全部字段、组件与子场景关联）。</summary>
        public static Entity DecodeEntity(ReadOnlySpan<byte> utf8Bytes, string sourceName = "<entity>")
        {
            if (utf8Bytes.Length >= 3 && utf8Bytes[0] == 0xEF && utf8Bytes[1] == 0xBB && utf8Bytes[2] == 0xBF)
                utf8Bytes = utf8Bytes[3..];
            JsonDocument document;
            try
            {
                document = JsonDocument.Parse(utf8Bytes.ToArray());
            }
            catch (JsonException ex)
            {
                throw Format($"单实体 JSON 语法错误（{sourceName}）：{ex.Message}");
            }
            using (document)
            {
                return ReadEntity(document.RootElement, 0, sourceName, FormatVersion);
            }
        }

        // ---- 写 ----

        private static void WriteDocument(Utf8JsonWriter writer, Scene scene)
        {
            writer.WriteStartObject();
            bool referenced = scene.Entities?.Exists(entity => entity?.MeshRenderer?.MeshPath != null) == true;
            bool hasCamera = scene.Entities?.Exists(entity => entity?.Camera != null) == true;
            bool extended = scene.Entities?.Exists(entity => entity?.Components.Count > 0) == true;
            bool hasV5 = !string.IsNullOrEmpty(scene.AssetGuid) ||
                         scene.Entities?.Exists(entity =>
                             entity?.SceneInstance != null ||
                             entity?.Scripts?.Count > 0 ||
                             !string.IsNullOrEmpty(entity?.MeshRenderer?.MeshGuid) ||
                             !string.IsNullOrEmpty(entity?.MeshRenderer?.ShaderGuid)) == true;
            int version = hasV5 ? 5 : extended ? 4 : hasCamera ? 3 : referenced ? 2 : 1;
            writer.WriteNumber("formatVersion", version);
            if (!string.IsNullOrEmpty(scene.AssetGuid))
            {
                writer.WriteString("assetGuid", Assets.AssetMeta.NormalizeGuid(scene.AssetGuid));
            }
            writer.WritePropertyName("scene");
            writer.WriteStartObject();
            writer.WriteString("name", scene.Name ?? string.Empty);
            writer.WritePropertyName("entities");
            writer.WriteStartArray();
            if (scene.Entities != null)
            {
                var ids = version >= 4 ? new HashSet<string>(StringComparer.Ordinal) : null;
                foreach (Entity entity in scene.Entities)
                {
                    if (entity != null && ids?.Add(IdentityKey(entity.Id)) == false)
                        throw new ArgumentException($"Duplicate entity id: {entity.Id}.");
                    WriteEntity(writer, entity, version >= 4);
                }
            }
            writer.WriteEndArray();
            writer.WriteEndObject();
            writer.WriteEndObject();
        }

        private static void WriteEntity(Utf8JsonWriter writer, Entity entity, bool extended)
        {
            if (entity == null)
            {
                throw new ArgumentException("保存场景：实体列表里有空项（null），不替你跳过");
            }
            if (string.IsNullOrEmpty(entity.Id))
            {
                // 空 id 写出去，Load 一定按「必填字段 id」拒绝 —— 与其留一份读不回来的文件，不如当场报。
                throw new ArgumentException("保存场景：实体缺少 id（持久身份不能为空）");
            }
            if (entity.Transform == null)
            {
                throw new ArgumentException($"保存场景：实体 {entity.Id} 缺少 Transform（不替你补默认值）");
            }
            writer.WriteStartObject();
            writer.WriteString("id", entity.Id);
            writer.WriteString("name", entity.Name ?? string.Empty);
            writer.WritePropertyName("transform");
            WriteTransform(writer, entity.Transform);
            if (entity.Camera is Camera camera)
            {
                if (camera.InvalidField is string field)
                    throw new ArgumentException($"Entity {entity.Id}: invalid camera.{field}");
                writer.WriteStartObject("camera");
                writer.WriteNumber("verticalFovDegrees", camera.VerticalFovDegrees);
                writer.WriteNumber("nearClip", camera.NearClip);
                writer.WriteNumber("farClip", camera.FarClip);
                writer.WriteEndObject();
            }
            if (extended)
            {
                writer.WriteStartArray("components");
                foreach (var component in entity.Components)
                {
                    writer.WriteStartObject();
                    writer.WriteString("type", component.Id);
                    writer.WriteNumber("version", component.Version);
                    writer.WritePropertyName("data");
                    writer.WriteRawValue(component.Data.GetRawText());
                    writer.WriteEndObject();
                }
                writer.WriteEndArray();
            }
            if (entity.Scripts?.Count > 0)
            {
                var seenScripts = new HashSet<string>(StringComparer.Ordinal);
                writer.WriteStartArray("scripts");
                foreach (var script in entity.Scripts)
                {
                    if (script == null)
                        throw new ArgumentException($"Entity {entity.Id}: scripts contains null entry.");
                    if (!seenScripts.Add(script.Id))
                        throw new ArgumentException($"Entity {entity.Id}: duplicate script id '{script.Id}'.");
                    writer.WriteStartObject();
                    writer.WriteString("id", script.Id);
                    writer.WriteBoolean("enabled", script.Enabled);
                    writer.WritePropertyName("fields");
                    writer.WriteRawValue(script.Fields.GetRawText());
                    writer.WriteEndObject();
                }
                writer.WriteEndArray();
            }
            if (entity.SceneInstance is SceneInstanceLink instanceLink)
            {
                WriteSceneInstance(writer, entity, instanceLink);
            }
            writer.WritePropertyName("meshRenderer");
            if (entity.MeshRenderer == null)
            {
                writer.WriteNullValue();
            }
            else
            {
                WriteMeshRenderer(writer, entity);
            }
            writer.WriteEndObject();
        }

        private static void WriteSceneInstance(Utf8JsonWriter writer, Entity entity, SceneInstanceLink link)
        {
            if (string.IsNullOrWhiteSpace(link.SourceScenePath) || !MeshRenderer.ValidMeshPath(link.SourceScenePath))
                throw new ArgumentException($"Entity {entity.Id}: sceneInstance.sourceScenePath must be a valid relative path.");
            if (string.IsNullOrWhiteSpace(link.InstanceId))
                throw new ArgumentException($"Entity {entity.Id}: sceneInstance.instanceId cannot be empty.");
            if (string.IsNullOrWhiteSpace(link.SourceEntityId))
                throw new ArgumentException($"Entity {entity.Id}: sceneInstance.sourceEntityId cannot be empty.");
            writer.WriteStartObject("sceneInstance");
            if (!string.IsNullOrEmpty(link.SourceSceneGuid))
                writer.WriteString("sourceSceneGuid", Assets.AssetMeta.NormalizeGuid(link.SourceSceneGuid));
            writer.WriteString("sourceScenePath", link.SourceScenePath.Replace('\\', '/'));
            writer.WriteString("instanceId", link.InstanceId);
            writer.WriteString("sourceEntityId", link.SourceEntityId);
            writer.WriteStartArray("overrides");
            foreach (string key in link.NormalizedOverrides())
                writer.WriteStringValue(key);
            writer.WriteEndArray();
            writer.WriteEndObject();
        }

        private static void WriteTransform(Utf8JsonWriter writer, Transform transform)
        {
            writer.WriteStartObject();
            writer.WritePropertyName("position");
            WriteFloat3(writer, transform.Position);
            writer.WritePropertyName("rotation");
            WriteFloat3(writer, transform.Rotation);
            writer.WritePropertyName("scale");
            WriteFloat3(writer, transform.Scale);
            writer.WriteEndObject();
        }

        private static void WriteMeshRenderer(Utf8JsonWriter writer, Entity entity)
        {
            MeshRenderer renderer = entity.MeshRenderer;
            if (string.IsNullOrEmpty(renderer.ShaderPath))
            {
                throw new ArgumentException($"保存场景：实体 {entity.Id} 的 MeshRenderer 缺少 ShaderPath（资源按名字持久化）");
            }
            string geometryError = renderer.GeometryError();
            if (geometryError != null) throw new ArgumentException($"Entity {entity.Id}: {geometryError}");
            writer.WriteStartObject();
            _ = ShaderReference.Parse(renderer.ShaderPath);
            writer.WriteString("shaderPath", renderer.ShaderPath);
            if (!string.IsNullOrEmpty(renderer.ShaderGuid))
                writer.WriteString("shaderGuid", Assets.AssetMeta.NormalizeGuid(renderer.ShaderGuid));
            writer.WritePropertyName("color");
            WriteFloat3(writer, renderer.Color);
            if (renderer.MeshPath != null)
            {
                writer.WriteString("meshPath", renderer.MeshPath);
                if (!string.IsNullOrEmpty(renderer.MeshGuid))
                    writer.WriteString("meshGuid", Assets.AssetMeta.NormalizeGuid(renderer.MeshGuid));
                writer.WriteEndObject();
                return;
            }
            writer.WritePropertyName("vertices");
            writer.WriteStartArray();
            foreach (float value in renderer.Vertices)
            {
                writer.WriteNumberValue(value);
            }
            writer.WriteEndArray();
            writer.WriteEndObject();
        }

        private static void WriteFloat3(Utf8JsonWriter writer, float3 value)
        {
            writer.WriteStartArray();
            writer.WriteNumberValue(value.x);
            writer.WriteNumberValue(value.y);
            writer.WriteNumberValue(value.z);
            writer.WriteEndArray();
        }

        // ---- 读 ----

        private static Scene ReadDocument(JsonElement root, string path)
        {
            if (root.ValueKind != JsonValueKind.Object)
            {
                throw Format($"场景文件根节点不是 JSON 对象：{path}");
            }
            JsonElement versionElement = RequireProperty(root, "formatVersion", "顶层", path);
            if (versionElement.ValueKind != JsonValueKind.Number || !versionElement.TryGetInt32(out int version))
            {
                throw Format($"formatVersion 不是整数：{path}");
            }
            if (version < 1 || version > FormatVersion)
            {
                throw Format($"formatVersion 不支持：文件是 {version}，本程序支持 1 至 {FormatVersion}（{path}）");
            }

            JsonElement sceneElement = RequireProperty(root, "scene", "顶层", path);
            if (sceneElement.ValueKind != JsonValueKind.Object)
            {
                throw Format($"字段 scene 不是 JSON 对象：{path}");
            }
            Scene scene = new Scene();
            if (root.TryGetProperty("assetGuid", out JsonElement guidElement) && guidElement.ValueKind != JsonValueKind.Null)
            {
                if (version < 5)
                    throw Format($"顶层 assetGuid 需要 formatVersion >= 5：{path}");
                if (guidElement.ValueKind != JsonValueKind.String ||
                    !Assets.AssetMeta.TryNormalizeGuid(guidElement.GetString(), out string normGuid))
                    throw Format($"顶层 assetGuid 不是合法 UUID：{path}");
                scene.AssetGuid = normGuid;
            }
            scene.Name = ReadString(sceneElement, "name", "scene", path);
            JsonElement entities = RequireProperty(sceneElement, "entities", "scene", path);
            if (entities.ValueKind != JsonValueKind.Array)
            {
                throw Format($"字段 scene.entities 不是数组：{path}");
            }
            var ids = version >= 4 ? new HashSet<string>(StringComparer.Ordinal) : null;
            int index = 0;
            foreach (JsonElement item in entities.EnumerateArray())
            {
                var entity = ReadEntity(item, index, path, version);
                if (ids?.Add(IdentityKey(entity.Id)) == false)
                    throw Format($"entities[{index}].id: duplicate '{entity.Id}' ({path}).");
                scene.Entities.Add(entity);
                ++index;
            }
            return scene;
        }

        // Compare UUID values without changing their stored spelling or reinterpreting legacy opaque IDs.
        private static string IdentityKey(string id) => Guid.TryParse(id, out var uuid) ? uuid.ToString("D") : id;

        private static void ReadComponents(JsonElement element, Entity entity, string label, string path, int version)
        {
            int count = 0;
            foreach (var property in element.EnumerateObject())
                if (property.NameEquals("components")) ++count;
            string field = $"{label} ({entity.Id}).components";
            if (version < 4)
            {
                if (count != 0) throw Format($"{field} requires v4 ({path}).");
                return;
            }
            if (count != 1 || element.GetProperty("components").ValueKind != JsonValueKind.Array)
                throw Format($"{field}: expected exactly one array ({path}).");
            var records = new Dictionary<string, SceneComponentData>(StringComparer.Ordinal);
            foreach (var item in element.GetProperty("components").EnumerateArray())
            {
                string key = $"{field}[{records.Count}]";
                if (item.ValueKind != JsonValueKind.Object) throw Format($"{key}: expected object ({path}).");
                var seen = new HashSet<string>(StringComparer.Ordinal);
                foreach (var property in item.EnumerateObject())
                    if (property.Name is not ("type" or "version" or "data") || !seen.Add(property.Name))
                        throw Format($"{key}.{property.Name}: unknown or duplicate ({path}).");
                string id = ReadString(item, "type", key, path);
                var schema = RequireProperty(item, "version", key, path);
                if (schema.ValueKind != JsonValueKind.Number || !schema.TryGetInt32(out int number))
                    throw Format($"{key}.version: expected integer ({path}).");
                var data = RequireProperty(item, "data", key, path);
                SceneComponentData record;
                try { record = new SceneComponentData(id, number, data); }
                catch (SceneFormatException e) { throw Format($"{key}: {e.Message} ({path})"); }
                if (!records.TryAdd(id, record)) throw Format($"{key}.type: duplicate '{id}' ({path}).");
            }
            entity.InitializeComponents(records.Values);
        }

        private static void ReadScripts(JsonElement element, Entity entity, string label, string path, int version)
        {
            int count = 0;
            foreach (var property in element.EnumerateObject())
                if (property.NameEquals("scripts")) ++count;
            if (count == 0) return;
            string field = $"{label} ({entity.Id}).scripts";
            if (version < 5)
                throw Format($"{field} requires v5 ({path}).");
            if (count != 1)
                throw Format($"{field}: duplicate scripts property ({path}).");
            var scriptsEl = element.GetProperty("scripts");
            if (scriptsEl.ValueKind == JsonValueKind.Null) return;
            if (scriptsEl.ValueKind != JsonValueKind.Array)
                throw Format($"{field}: expected array ({path}).");

            var list = new List<EntityScriptData>();
            var seenIds = new HashSet<string>(StringComparer.Ordinal);
            foreach (var item in scriptsEl.EnumerateArray())
            {
                string key = $"{field}[{list.Count}]";
                if (item.ValueKind != JsonValueKind.Object)
                    throw Format($"{key}: expected object ({path}).");
                var seenProps = new HashSet<string>(StringComparer.Ordinal);
                foreach (var prop in item.EnumerateObject())
                {
                    if (prop.Name is not ("id" or "enabled" or "fields") || !seenProps.Add(prop.Name))
                        throw Format($"{key}.{prop.Name}: unknown or duplicate ({path}).");
                }
                string id = ReadString(item, "id", key, path);
                if (string.IsNullOrWhiteSpace(id))
                    throw Format($"{key}.id: cannot be empty ({path}).");
                bool enabled = true;
                if (item.TryGetProperty("enabled", out var enabledEl))
                {
                    if (enabledEl.ValueKind is not (JsonValueKind.True or JsonValueKind.False))
                        throw Format($"{key}.enabled: expected boolean ({path}).");
                    enabled = enabledEl.GetBoolean();
                }
                EntityScriptData record;
                try
                {
                    if (item.TryGetProperty("fields", out var fieldsEl))
                    {
                        if (fieldsEl.ValueKind != JsonValueKind.Object)
                            throw Format($"{key}.fields: expected object ({path}).");
                        record = new EntityScriptData(id, enabled, fieldsEl);
                    }
                    else
                    {
                        record = EntityScriptData.CreateEmpty(id, enabled);
                    }
                }
                catch (SceneFormatException ex)
                {
                    throw Format($"{key}: {ex.Message} ({path})");
                }
                if (!seenIds.Add(id))
                    throw Format($"{key}.id: duplicate '{id}' ({path}).");
                list.Add(record);
            }
            entity.InitializeScripts(list);
        }

        private static Entity ReadEntity(JsonElement element, int index, string path, int version)
        {
            string label = $"entities[{index}]";
            if (element.ValueKind != JsonValueKind.Object)
            {
                throw Format($"字段 {label} 不是 JSON 对象：{path}");
            }
            Entity entity = new Entity();
            entity.Id = ReadString(element, "id", label, path);
            if (entity.Id.Length == 0)
            {
                throw Format($"必填字段 {label}.id 是空字符串：{path}");
            }
            entity.Name = ReadString(element, "name", label, path);
            ReadComponents(element, entity, label, path, version);
            ReadScripts(element, entity, label, path, version);
            JsonElement transform = RequireProperty(element, "transform", label, path);
            if (transform.ValueKind != JsonValueKind.Object)
            {
                throw Format($"字段 {label}.transform 不是 JSON 对象：{path}");
            }
            entity.Transform = new Transform
            {
                Position = ReadFloat3(transform, "position", label + ".transform", path),
                Rotation = ReadFloat3(transform, "rotation", label + ".transform", path),
                Scale = ReadFloat3(transform, "scale", label + ".transform", path),
            };
            if (version >= 3 && element.TryGetProperty("camera", out var lens) && lens.ValueKind != JsonValueKind.Null)
            {
                if (lens.ValueKind != JsonValueKind.Object) throw Format($"{label}.camera: expected object ({path})");
                float ReadLens(string field)
                {
                    var value = RequireProperty(lens, field, label + ".camera", path);
                    if (value.ValueKind != JsonValueKind.Number || !value.TryGetSingle(out float number) || !float.IsFinite(number))
                        throw Format($"{label}.camera.{field}: expected finite number ({path})");
                    return number;
                }
                entity.Camera = new Camera { VerticalFovDegrees = ReadLens("verticalFovDegrees"),
                    NearClip = ReadLens("nearClip"), FarClip = ReadLens("farClip") };
                if (entity.Camera.InvalidField is string field) throw Format($"{label}.camera.{field}: invalid lens ({path})");
            }
            if (element.TryGetProperty("sceneInstance", out JsonElement instEl) && instEl.ValueKind != JsonValueKind.Null)
            {
                if (version < 5)
                    throw Format($"{label}.sceneInstance requires v5 ({path})");
                entity.SceneInstance = ReadSceneInstance(instEl, label + ".sceneInstance", path);
            }
            if (!element.TryGetProperty("meshRenderer", out JsonElement renderer) ||
                renderer.ValueKind == JsonValueKind.Null)
            {
                entity.MeshRenderer = null;
                return entity;
            }
            if (renderer.ValueKind != JsonValueKind.Object)
            {
                throw Format($"字段 {label}.meshRenderer 既不是 JSON 对象也不是 null：{path}");
            }
            string rendererLabel = label + ".meshRenderer";
            MeshRenderer mesh = new MeshRenderer();
            mesh.ShaderPath = ReadString(renderer, "shaderPath", rendererLabel, path);
            if (mesh.ShaderPath.Length == 0)
            {
                throw Format($"必填字段 {rendererLabel}.shaderPath 是空字符串：{path}");
            }
            try { _ = ShaderReference.Parse(mesh.ShaderPath); }
            catch (FormatException ex) { throw Format($"{rendererLabel}.shaderPath: {ex.Message} ({path})"); }
            if (renderer.TryGetProperty("shaderGuid", out JsonElement shaderGuidEl) && shaderGuidEl.ValueKind != JsonValueKind.Null)
            {
                if (version < 5) throw Format($"{rendererLabel}.shaderGuid requires v5 ({path})");
                if (shaderGuidEl.ValueKind != JsonValueKind.String ||
                    !Assets.AssetMeta.TryNormalizeGuid(shaderGuidEl.GetString(), out string normShaderGuid))
                    throw Format($"{rendererLabel}.shaderGuid: invalid uuid ({path})");
                mesh.ShaderGuid = normShaderGuid;
            }
            mesh.Color = ReadFloat3(renderer, "color", rendererLabel, path);
            if (version >= 2 && renderer.TryGetProperty("meshPath", out JsonElement resource))
            {
                if (renderer.TryGetProperty("vertices", out _) || resource.ValueKind != JsonValueKind.String ||
                    !MeshRenderer.ValidMeshPath(resource.GetString()))
                    throw Format($"Invalid {rendererLabel}.meshPath or conflicting vertices: {path}");
                mesh.Vertices = null;
                mesh.MeshPath = resource.GetString();
                if (renderer.TryGetProperty("meshGuid", out JsonElement meshGuidEl) && meshGuidEl.ValueKind != JsonValueKind.Null)
                {
                    if (version < 5) throw Format($"{rendererLabel}.meshGuid requires v5 ({path})");
                    if (meshGuidEl.ValueKind != JsonValueKind.String ||
                        !Assets.AssetMeta.TryNormalizeGuid(meshGuidEl.GetString(), out string normMeshGuid))
                        throw Format($"{rendererLabel}.meshGuid: invalid uuid ({path})");
                    mesh.MeshGuid = normMeshGuid;
                }
                entity.MeshRenderer = mesh;
                return entity;
            }
            if (renderer.TryGetProperty("meshGuid", out _))
                throw Format($"{rendererLabel}.meshGuid requires meshPath ({path})");
            JsonElement vertices = RequireProperty(renderer, "vertices", rendererLabel, path);
            mesh.Vertices = ReadFloatArray(vertices, MeshRenderer.VertexFloatCount,
                rendererLabel + ".vertices", path);
            entity.MeshRenderer = mesh;
            return entity;
        }

        private static SceneInstanceLink ReadSceneInstance(JsonElement element, string label, string path)
        {
            if (element.ValueKind != JsonValueKind.Object)
                throw Format($"{label}: expected object ({path})");
            var seen = new HashSet<string>(StringComparer.Ordinal);
            foreach (var prop in element.EnumerateObject())
            {
                if (prop.Name is not ("sourceSceneGuid" or "sourceScenePath" or "instanceId" or "sourceEntityId" or "overrides")
                    || !seen.Add(prop.Name))
                    throw Format($"{label}.{prop.Name}: unknown or duplicate ({path})");
            }
            var link = new SceneInstanceLink();
            if (element.TryGetProperty("sourceSceneGuid", out JsonElement guidEl) && guidEl.ValueKind != JsonValueKind.Null)
            {
                if (guidEl.ValueKind != JsonValueKind.String ||
                    !Assets.AssetMeta.TryNormalizeGuid(guidEl.GetString(), out string normGuid))
                    throw Format($"{label}.sourceSceneGuid: invalid uuid ({path})");
                link.SourceSceneGuid = normGuid;
            }
            string srcPath = ReadString(element, "sourceScenePath", label, path);
            if (string.IsNullOrWhiteSpace(srcPath) || !MeshRenderer.ValidMeshPath(srcPath))
                throw Format($"{label}.sourceScenePath: invalid relative path ({path})");
            link.SourceScenePath = srcPath.Replace('\\', '/');
            link.InstanceId = ReadString(element, "instanceId", label, path);
            if (string.IsNullOrWhiteSpace(link.InstanceId))
                throw Format($"{label}.instanceId: cannot be empty ({path})");
            link.SourceEntityId = ReadString(element, "sourceEntityId", label, path);
            if (string.IsNullOrWhiteSpace(link.SourceEntityId))
                throw Format($"{label}.sourceEntityId: cannot be empty ({path})");
            if (element.TryGetProperty("overrides", out JsonElement overridesEl) && overridesEl.ValueKind != JsonValueKind.Null)
            {
                if (overridesEl.ValueKind != JsonValueKind.Array)
                    throw Format($"{label}.overrides: expected array ({path})");
                var dedup = new SortedSet<string>(StringComparer.Ordinal);
                int oi = 0;
                foreach (JsonElement item in overridesEl.EnumerateArray())
                {
                    if (item.ValueKind != JsonValueKind.String)
                        throw Format($"{label}.overrides[{oi}]: expected string ({path})");
                    string key = item.GetString() ?? string.Empty;
                    if (string.IsNullOrWhiteSpace(key))
                        throw Format($"{label}.overrides[{oi}]: cannot be empty ({path})");
                    dedup.Add(key);
                    ++oi;
                }
                link.Overrides = new List<string>(dedup);
            }
            return link;
        }

        private static JsonElement RequireProperty(JsonElement parent, string name, string label, string path)
        {
            if (!parent.TryGetProperty(name, out JsonElement value))
            {
                throw Format($"缺少必填字段 {label}.{name}：{path}");
            }
            return value;
        }

        private static string ReadString(JsonElement parent, string name, string label, string path)
        {
            JsonElement value = RequireProperty(parent, name, label, path);
            if (value.ValueKind != JsonValueKind.String)
            {
                throw Format($"字段 {label}.{name} 不是字符串：{path}");
            }
            return value.GetString() ?? string.Empty;
        }

        private static float3 ReadFloat3(JsonElement parent, string name, string label, string path)
        {
            JsonElement value = RequireProperty(parent, name, label, path);
            float[] values = ReadFloatArray(value, 3, label + "." + name, path);
            return SceneValues.Vec(values[0], values[1], values[2]);
        }

        private static float[] ReadFloatArray(JsonElement element, int expectedLength, string label, string path)
        {
            if (element.ValueKind != JsonValueKind.Array)
            {
                throw Format($"字段 {label} 不是数组：{path}");
            }
            int length = element.GetArrayLength();
            if (length != expectedLength)
            {
                throw Format($"字段 {label} 的元素个数是 {length}，期望 {expectedLength}：{path}");
            }
            float[] values = new float[expectedLength];
            int index = 0;
            foreach (JsonElement item in element.EnumerateArray())
            {
                if (item.ValueKind != JsonValueKind.Number || !item.TryGetSingle(out float value))
                {
                    throw Format($"字段 {label} 的第 {index} 个元素不是 float 数字：{path}");
                }
                values[index] = value;
                ++index;
            }
            return values;
        }

        /// <summary>按 3D-08 / ASSET-06 稳定 GUID 解析场景中已移动/改名的网格与着色器路径（原地刷新内存路径并返回诊断列表，不静默写盘）。</summary>
        public static IReadOnlyList<Assets.AssetReferenceResolution> ResolveAssetReferences(
            Scene scene, string contentRoot, Assets.AssetIdentityIndex index = null)
        {
            ArgumentNullException.ThrowIfNull(scene);
            var diagnostics = new List<Assets.AssetReferenceResolution>();
            if (index == null)
            {
                if (string.IsNullOrWhiteSpace(contentRoot) || !Directory.Exists(contentRoot)) return diagnostics;
                string full = Path.TrimEndingDirectorySeparator(Path.GetFullPath(contentRoot));
                string leaf = Path.GetFileName(full);
                if (string.Equals(leaf, Assets.AssetArtifactManifest.AssetRootName, StringComparison.OrdinalIgnoreCase) ||
                    string.Equals(leaf, Assets.AssetArtifactManifest.ContentRootName, StringComparison.OrdinalIgnoreCase))
                {
                    string parent = Path.GetDirectoryName(full);
                    if (!string.IsNullOrWhiteSpace(parent) &&
                        (Assets.AssetArtifactManifest.Exists(parent) ||
                         Directory.Exists(Path.Combine(parent, Assets.AssetArtifactManifest.AssetRootName))))
                    {
                        index = Assets.AssetIdentityIndex.BuildForProject(parent);
                    }
                }
                else if (Directory.Exists(Path.Combine(full, Assets.AssetArtifactManifest.AssetRootName)) ||
                         Assets.AssetArtifactManifest.Exists(full))
                {
                    index = Assets.AssetIdentityIndex.BuildForProject(full);
                }
                index ??= Assets.AssetIdentityIndex.Build(full);
            }
            foreach (var entity in scene.Entities)
            {
                var mr = entity?.MeshRenderer;
                if (mr == null) continue;
                if (!string.IsNullOrEmpty(mr.ShaderGuid))
                {
                    string shaderFile = mr.ShaderPath.EndsWith(".slang", StringComparison.OrdinalIgnoreCase)
                        ? mr.ShaderPath
                        : mr.ShaderPath + ".slang";
                    var res = index.Resolve(mr.ShaderGuid, shaderFile);
                    if (res.Kind == Assets.AssetReferenceResolutionKind.ResolvedByGuid)
                    {
                        mr.ShaderPath = res.ResolvedPath.EndsWith(".slang", StringComparison.OrdinalIgnoreCase)
                            ? res.ResolvedPath[..^6]
                            : res.ResolvedPath;
                    }
                    else if (res.Kind is Assets.AssetReferenceResolutionKind.Conflict or Assets.AssetReferenceResolutionKind.Missing
                             or Assets.AssetReferenceResolutionKind.ResolvedByPathFallback)
                    {
                        diagnostics.Add(res);
                    }
                }
                if (!string.IsNullOrEmpty(mr.MeshGuid))
                {
                    // ASSET-06 D2：优先按运行时资产根（CAAssets/ + AssetArtifacts.json）解析 GUID，支持无源稀疏工程移动后加载。
                    var res = !string.IsNullOrEmpty(index.AssetRoot)
                        ? index.ResolveRuntimeAsset(mr.MeshGuid, mr.MeshPath)
                        : index.Resolve(mr.MeshGuid, mr.MeshPath);
                    if (res.Kind != Assets.AssetReferenceResolutionKind.ResolvedByGuid &&
                        res.Kind != Assets.AssetReferenceResolutionKind.Conflict &&
                        !string.IsNullOrEmpty(index.SourceRoot))
                    {
                        var srcRes = index.Resolve(mr.MeshGuid, mr.MeshPath);
                        if (srcRes.Kind == Assets.AssetReferenceResolutionKind.ResolvedByGuid ||
                            srcRes.Kind == Assets.AssetReferenceResolutionKind.Conflict)
                            res = srcRes;
                    }
                    if (res.Kind == Assets.AssetReferenceResolutionKind.ResolvedByGuid)
                    {
                        string resolved = res.ResolvedPath;
                        if (resolved.EndsWith(".obj", StringComparison.OrdinalIgnoreCase) &&
                            mr.MeshPath != null && mr.MeshPath.EndsWith(".mesh", StringComparison.OrdinalIgnoreCase))
                        {
                            mr.MeshPath = resolved[..^4] + ".mesh";
                        }
                        else
                        {
                            mr.MeshPath = resolved;
                        }
                    }
                    else if (res.Kind is Assets.AssetReferenceResolutionKind.Conflict or Assets.AssetReferenceResolutionKind.Missing
                             or Assets.AssetReferenceResolutionKind.ResolvedByPathFallback)
                    {
                        diagnostics.Add(res);
                    }
                }
            }
            return diagnostics;
        }

        private static SceneFormatException Format(string message)
        {
            return new SceneFormatException(message);
        }
    }
}
