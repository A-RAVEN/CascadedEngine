using System;
using System.Buffers;
using System.Collections.Generic;
using System.Linq;
using System.Numerics;
using System.Reflection;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Scripting.Managed.Scene;

/// <summary>Marks a concrete <see cref="EntityBehavior"/> subclass with a stable script ID for .scene serialization.</summary>
[AttributeUsage(AttributeTargets.Class, Inherited = false)]
public sealed class EntityScriptAttribute(string id) : Attribute
{
    public string Id { get; } = id;
    public string DisplayName { get; set; }
}

/// <summary>Explicitly exposes a public field or property of an <see cref="EntityBehavior"/> in the Inspector and .scene JSON.</summary>
[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property, Inherited = true)]
public sealed class InspectableAttribute : Attribute
{
    public string DisplayName { get; set; }
}

/// <summary>
/// Dimension-agnostic base class for attachable entity behavior scripts (SCRIPT-01).
/// Executed only in active gameplay runtimes (Editor Play copy and standalone CascadedPlayer.exe), never during Editor Edit mode.
/// </summary>
public abstract class EntityBehavior
{
    public Scene Scene { get; internal set; }
    public Entity Entity { get; internal set; }
    public string EntityId => Entity?.Id ?? string.Empty;
    public Transform Transform => Entity?.Transform;
    public bool Enabled { get; set; } = true;
    internal EntityBehaviorHost Host { get; set; }

    public virtual void OnStart() { }
    public virtual void OnUpdate(GameUpdateContext update) { }
    public virtual void OnFixedUpdate(double fixedDeltaSeconds) { }
    public virtual void OnDestroy() { }

    protected bool TryGetComponent<T>(out T value) where T : struct
    {
        if (Entity == null)
        {
            value = default;
            return false;
        }
        return Entity.TryGetComponent(out value);
    }

    protected T GetComponent<T>() where T : struct
    {
        if (Entity == null)
            throw new InvalidOperationException($"{GetType().Name} is not attached to an Entity.");
        return Entity.GetComponent<T>();
    }

    protected void SetComponent<T>(T value) where T : struct
    {
        if (Entity == null)
            throw new InvalidOperationException($"{GetType().Name} is not attached to an Entity.");
        Entity.SetComponent(value);
    }

    protected T GetBehavior<T>() where T : EntityBehavior => Host?.FindBehavior<T>(Entity);
}

/// <summary>
/// Detached immutable script attachment record persisted on <see cref="Entity.Scripts"/>.
/// Holds zero references to game assemblies or reflection metadata so snapshots and undo history stay ALC-unload safe.
/// </summary>
public sealed class EntityScriptData
{
    public string Id { get; }
    public bool Enabled { get; }
    public JsonElement Fields { get; }

    public EntityScriptData(string id, bool enabled, JsonElement fields)
    {
        if (string.IsNullOrWhiteSpace(id) || id.Trim() != id || id.Any(char.IsControl))
            throw new SceneFormatException("Invalid entity script id.");
        if (fields.ValueKind != JsonValueKind.Object)
            throw new SceneFormatException($"Expected {id}.fields JSON object.");
        Id = id;
        Enabled = enabled;
        Fields = fields.Clone();
    }

    internal static EntityScriptData CreateEmpty(string id, bool enabled = true)
    {
        using var doc = JsonDocument.Parse("{}");
        return new EntityScriptData(id, enabled, doc.RootElement);
    }

    internal static EntityScriptData FromFieldsUtf8(string id, bool enabled, ReadOnlySpan<byte> fieldsUtf8)
    {
        using var doc = JsonDocument.Parse(fieldsUtf8.ToArray());
        return new EntityScriptData(id, enabled, doc.RootElement);
    }

    internal byte[] EncodeFieldsUtf8() => Encoding.UTF8.GetBytes(Fields.GetRawText());

    internal EntityScriptData Snapshot() => new(Id, Enabled, Fields);

    public EntityScriptData WithEnabled(bool enabled) => new(Id, enabled, Fields);

    public EntityScriptData WithField(string key, JsonElement value)
    {
        if (string.IsNullOrWhiteSpace(key))
            throw new ArgumentException("Script field key cannot be empty.", nameof(key));
        var buffer = new ArrayBufferWriter<byte>();
        using (var writer = new Utf8JsonWriter(buffer))
        {
            writer.WriteStartObject();
            bool replaced = false;
            foreach (var prop in Fields.EnumerateObject())
            {
                writer.WritePropertyName(prop.Name);
                if (string.Equals(prop.Name, key, StringComparison.Ordinal))
                {
                    value.WriteTo(writer);
                    replaced = true;
                }
                else
                {
                    prop.Value.WriteTo(writer);
                }
            }
            if (!replaced)
            {
                writer.WritePropertyName(key);
                value.WriteTo(writer);
            }
            writer.WriteEndObject();
        }
        using var doc = JsonDocument.Parse(buffer.WrittenMemory);
        return new EntityScriptData(Id, Enabled, doc.RootElement);
    }
}

/// <summary>Metadata and reflection accessor for a single inspectable field/property on an <see cref="EntityBehavior"/>.</summary>
public sealed class EntityScriptFieldDescriptor
{
    private FieldInfo m_field;
    private PropertyInfo m_property;
    private Type m_enumType;

    internal EntityScriptFieldDescriptor(
        string key,
        string displayName,
        FieldKind kind,
        IReadOnlyList<string> options,
        JsonElement defaultValue,
        FieldInfo field,
        PropertyInfo property,
        Type enumType)
    {
        Key = key;
        DisplayName = string.IsNullOrWhiteSpace(displayName) ? key : displayName;
        Kind = kind;
        Options = options ?? Array.Empty<string>();
        DefaultValue = defaultValue.Clone();
        m_field = field;
        m_property = property;
        m_enumType = enumType;
    }

    public string Key { get; }
    public string DisplayName { get; }
    public FieldKind Kind { get; }
    public IReadOnlyList<string> Options { get; }
    public JsonElement DefaultValue { get; }

    internal bool TryReadFromJson(JsonElement element, out object value)
    {
        value = null;
        try
        {
            switch (Kind)
            {
                case FieldKind.Boolean:
                    if (element.ValueKind is JsonValueKind.True or JsonValueKind.False)
                    {
                        value = element.GetBoolean();
                        return true;
                    }
                    return false;
                case FieldKind.Int32:
                    if (element.ValueKind == JsonValueKind.Number && element.TryGetInt32(out int i))
                    {
                        value = i;
                        return true;
                    }
                    return false;
                case FieldKind.Single:
                    if (element.ValueKind == JsonValueKind.Number && element.TryGetSingle(out float f) && float.IsFinite(f))
                    {
                        value = f;
                        return true;
                    }
                    return false;
                case FieldKind.String:
                    if (element.ValueKind == JsonValueKind.Null)
                    {
                        value = string.Empty;
                        return true;
                    }
                    if (element.ValueKind == JsonValueKind.String)
                    {
                        value = element.GetString() ?? string.Empty;
                        return true;
                    }
                    return false;
                case FieldKind.Vector3:
                    if (element.ValueKind == JsonValueKind.Array && element.GetArrayLength() == 3 &&
                        element[0].TryGetSingle(out float vx) && float.IsFinite(vx) &&
                        element[1].TryGetSingle(out float vy) && float.IsFinite(vy) &&
                        element[2].TryGetSingle(out float vz) && float.IsFinite(vz))
                    {
                        value = new Vector3(vx, vy, vz);
                        return true;
                    }
                    return false;
                case FieldKind.Enum:
                    if (m_enumType != null && element.ValueKind == JsonValueKind.String)
                    {
                        string name = element.GetString();
                        if (!string.IsNullOrEmpty(name) &&
                            Options.Contains(name, StringComparer.Ordinal) &&
                            Enum.TryParse(m_enumType, name, ignoreCase: false, out object parsed) &&
                            Enum.IsDefined(m_enumType, parsed))
                        {
                            value = parsed;
                            return true;
                        }
                    }
                    return false;
                default:
                    return false;
            }
        }
        catch (Exception)
        {
            return false;
        }
    }

    internal void ApplyTo(EntityBehavior instance, JsonElement fieldsObject)
    {
        if (m_field == null && m_property == null) return;
        if (!fieldsObject.TryGetProperty(Key, out var raw)) return;
        if (!TryReadFromJson(raw, out object value)) return;
        if (m_field != null) m_field.SetValue(instance, value);
        else m_property?.SetValue(instance, value);
    }

    internal void Retire()
    {
        m_field = null;
        m_property = null;
        m_enumType = null;
    }
}

/// <summary>Discovered descriptor for a concrete <see cref="EntityBehavior"/> type.</summary>
public sealed class EntityBehaviorDescriptor
{
    private ConstructorInfo m_ctor;
    private readonly EntityScriptFieldDescriptor[] m_fields;
    private readonly byte[] m_defaultFieldsJson;

    internal EntityBehaviorDescriptor(
        string id,
        string displayName,
        string typeName,
        ConstructorInfo ctor,
        EntityScriptFieldDescriptor[] fields,
        byte[] defaultFieldsJson)
    {
        Id = id;
        DisplayName = string.IsNullOrWhiteSpace(displayName) ? id : displayName;
        TypeName = typeName;
        m_ctor = ctor;
        m_fields = fields;
        Fields = Array.AsReadOnly(fields);
        m_defaultFieldsJson = defaultFieldsJson;
    }

    public string Id { get; }
    public string DisplayName { get; }
    public string TypeName { get; }
    public IReadOnlyList<EntityScriptFieldDescriptor> Fields { get; }

    public EntityScriptData CreateDefaultData(bool enabled = true) =>
        EntityScriptData.FromFieldsUtf8(Id, enabled, m_defaultFieldsJson);

    internal EntityBehavior CreateInstance(EntityScriptData data)
    {
        var ctor = m_ctor ?? throw new ObjectDisposedException($"EntityBehaviorDescriptor '{Id}' has been retired.");
        var instance = (EntityBehavior)ctor.Invoke(null);
        if (data != null && data.Fields.ValueKind == JsonValueKind.Object)
        {
            for (int i = 0; i < m_fields.Length; ++i)
                m_fields[i].ApplyTo(instance, data.Fields);
        }
        return instance;
    }

    internal void Retire()
    {
        m_ctor = null;
        for (int i = 0; i < m_fields.Length; ++i)
            m_fields[i].Retire();
    }
}

/// <summary>
/// Version-isolated registry of discovered <see cref="EntityBehavior"/> scripts for one <see cref="GameScriptVersion"/>.
/// Cleared thoroughly on <see cref="Retire"/> so collectible <see cref="System.Runtime.Loader.AssemblyLoadContext"/>s unload cleanly.
/// </summary>
public sealed class EntityBehaviorRegistry
{
    private static readonly HashSet<string> BaseBehaviorMembers = new(StringComparer.Ordinal)
    {
        nameof(EntityBehavior.Scene),
        nameof(EntityBehavior.Entity),
        nameof(EntityBehavior.EntityId),
        nameof(EntityBehavior.Transform),
        nameof(EntityBehavior.Enabled),
    };

    private readonly Dictionary<string, EntityBehaviorDescriptor> m_ids = new(StringComparer.Ordinal);
    private bool m_closed;

    public static EntityBehaviorRegistry Active => GameAssembly.Behaviors;
    public IReadOnlyCollection<EntityBehaviorDescriptor> Items => m_ids.Values;
    public EntityBehaviorDescriptor Find(string id) => string.IsNullOrEmpty(id) ? null : m_ids.GetValueOrDefault(id);

    public void Discover(Assembly assembly)
    {
        ArgumentNullException.ThrowIfNull(assembly);
        if (m_closed) throw new InvalidOperationException("EntityBehavior registration closed.");

        var types = assembly.GetTypes()
            .Where(t => t.IsClass && !t.IsAbstract)
            .OrderBy(t => t.FullName, StringComparer.Ordinal);

        foreach (var type in types)
        {
            var attr = type.GetCustomAttribute<EntityScriptAttribute>(inherit: false);
            bool isBehavior = typeof(EntityBehavior).IsAssignableFrom(type);
            if (!isBehavior && attr == null) continue;
            if (!isBehavior)
                throw new InvalidOperationException(
                    $"Type '{type.FullName}' is decorated with [EntityScript] but does not derive from EntityBehavior.");

            RegisterType(type, attr);
        }
    }

    public void RegisterType(Type type) => RegisterType(type, type?.GetCustomAttribute<EntityScriptAttribute>(inherit: false));

    private void RegisterType(Type type, EntityScriptAttribute attr)
    {
        ArgumentNullException.ThrowIfNull(type);
        if (m_closed) throw new InvalidOperationException("EntityBehavior registration closed.");
        if (!type.IsClass || type.IsAbstract || !typeof(EntityBehavior).IsAssignableFrom(type))
            throw new InvalidOperationException($"Type '{type.FullName}' must be a non-abstract EntityBehavior subclass.");

        var ctor = type.GetConstructor(BindingFlags.Instance | BindingFlags.Public, binder: null, Type.EmptyTypes, modifiers: null);
        if (ctor == null)
            throw new InvalidOperationException(
                $"EntityBehavior '{type.FullName}' must define a public parameterless constructor.");

        string id = attr != null ? attr.Id : type.FullName;
        if (string.IsNullOrWhiteSpace(id) || id.Trim() != id || id.Any(char.IsControl))
            throw new InvalidOperationException($"Invalid EntityBehavior script id '{id}' on type '{type.FullName}'.");

        if (m_ids.TryGetValue(id, out var existing))
            throw new InvalidOperationException(
                $"Duplicate EntityBehavior script id '{id}' from '{existing.TypeName}' and '{type.FullName}'.");

        string displayName = !string.IsNullOrWhiteSpace(attr?.DisplayName) ? attr.DisplayName : type.Name;
        var defaultInstance = (EntityBehavior)ctor.Invoke(null);
        var fields = DiscoverFields(type, defaultInstance, out byte[] defaultJson);
        m_ids.Add(id, new EntityBehaviorDescriptor(id, displayName, type.FullName ?? type.Name, ctor, fields, defaultJson));
    }

    private static EntityScriptFieldDescriptor[] DiscoverFields(Type type, EntityBehavior defaultInstance, out byte[] defaultJson)
    {
        var list = new List<EntityScriptFieldDescriptor>();
        var seenKeys = new HashSet<string>(StringComparer.Ordinal);

        // 1. Public instance fields
        foreach (var field in type.GetFields(BindingFlags.Instance | BindingFlags.Public)
            .OrderBy(f => f.MetadataToken))
        {
            if (field.IsInitOnly || field.IsLiteral || field.IsStatic) continue;
            if (field.GetCustomAttribute<NonSerializedAttribute>() != null ||
                field.GetCustomAttribute<JsonIgnoreAttribute>() != null)
                continue;
            var inspectable = field.GetCustomAttribute<InspectableAttribute>(inherit: true);
            if (inspectable == null && field.DeclaringType != type) continue;
            if (!TryClassifyType(field.FieldType, out FieldKind kind, out IReadOnlyList<string> options, out Type enumType))
                continue;
            if (!seenKeys.Add(field.Name)) continue;

            object rawVal = field.GetValue(defaultInstance);
            JsonElement defVal = SerializeValue(type.FullName, field.Name, kind, rawVal, options);
            list.Add(new EntityScriptFieldDescriptor(
                field.Name, inspectable?.DisplayName ?? field.Name, kind, options, defVal, field, null, enumType));
        }

        // 2. Public instance read/write properties
        foreach (var prop in type.GetProperties(BindingFlags.Instance | BindingFlags.Public)
            .OrderBy(p => p.MetadataToken))
        {
            if (prop.DeclaringType == typeof(EntityBehavior) || BaseBehaviorMembers.Contains(prop.Name)) continue;
            if (prop.GetIndexParameters().Length != 0) continue;
            if (prop.GetMethod == null || !prop.GetMethod.IsPublic || prop.SetMethod == null || !prop.SetMethod.IsPublic) continue;
            if (prop.GetCustomAttribute<JsonIgnoreAttribute>() != null) continue;
            var inspectable = prop.GetCustomAttribute<InspectableAttribute>(inherit: true);
            if (inspectable == null && prop.DeclaringType != type) continue;
            if (!TryClassifyType(prop.PropertyType, out FieldKind kind, out IReadOnlyList<string> options, out Type enumType))
                continue;
            if (!seenKeys.Add(prop.Name)) continue;

            object rawVal = prop.GetValue(defaultInstance);
            JsonElement defVal = SerializeValue(type.FullName, prop.Name, kind, rawVal, options);
            list.Add(new EntityScriptFieldDescriptor(
                prop.Name, inspectable?.DisplayName ?? prop.Name, kind, options, defVal, null, prop, enumType));
        }

        var buffer = new ArrayBufferWriter<byte>();
        using (var writer = new Utf8JsonWriter(buffer))
        {
            writer.WriteStartObject();
            foreach (var f in list)
            {
                writer.WritePropertyName(f.Key);
                f.DefaultValue.WriteTo(writer);
            }
            writer.WriteEndObject();
        }
        defaultJson = buffer.WrittenSpan.ToArray();
        return list.ToArray();
    }

    private static bool TryClassifyType(Type memberType, out FieldKind kind, out IReadOnlyList<string> options, out Type enumType)
    {
        options = Array.Empty<string>();
        enumType = null;
        if (memberType == typeof(bool)) { kind = FieldKind.Boolean; return true; }
        if (memberType == typeof(int)) { kind = FieldKind.Int32; return true; }
        if (memberType == typeof(float)) { kind = FieldKind.Single; return true; }
        if (memberType == typeof(string)) { kind = FieldKind.String; return true; }
        if (memberType == typeof(Vector3)) { kind = FieldKind.Vector3; return true; }
        if (memberType.IsEnum)
        {
            kind = FieldKind.Enum;
            options = Array.AsReadOnly(Enum.GetNames(memberType));
            enumType = memberType;
            return true;
        }
        kind = default;
        return false;
    }

    private static JsonElement SerializeValue(
        string ownerType,
        string memberName,
        FieldKind kind,
        object rawVal,
        IReadOnlyList<string> enumOptions)
    {
        var buffer = new ArrayBufferWriter<byte>();
        using (var writer = new Utf8JsonWriter(buffer))
        {
            switch (kind)
            {
                case FieldKind.Boolean:
                    writer.WriteBooleanValue(rawVal is bool b && b);
                    break;
                case FieldKind.Int32:
                    writer.WriteNumberValue(rawVal is int i ? i : 0);
                    break;
                case FieldKind.Single:
                {
                    float f = rawVal is float fv ? fv : 0f;
                    if (!float.IsFinite(f))
                        throw new InvalidOperationException($"EntityBehavior '{ownerType}.{memberName}' has non-finite default value.");
                    writer.WriteNumberValue(f);
                    break;
                }
                case FieldKind.String:
                    writer.WriteStringValue(rawVal as string ?? string.Empty);
                    break;
                case FieldKind.Vector3:
                {
                    var v = rawVal is Vector3 vec ? vec : Vector3.Zero;
                    if (!float.IsFinite(v.X) || !float.IsFinite(v.Y) || !float.IsFinite(v.Z))
                        throw new InvalidOperationException($"EntityBehavior '{ownerType}.{memberName}' has non-finite default Vector3.");
                    writer.WriteStartArray();
                    writer.WriteNumberValue(v.X);
                    writer.WriteNumberValue(v.Y);
                    writer.WriteNumberValue(v.Z);
                    writer.WriteEndArray();
                    break;
                }
                case FieldKind.Enum:
                {
                    string name = rawVal != null ? Enum.GetName(rawVal.GetType(), rawVal) : null;
                    if (string.IsNullOrEmpty(name))
                        name = enumOptions.Count > 0 ? enumOptions[0] : string.Empty;
                    writer.WriteStringValue(name);
                    break;
                }
                default:
                    throw new InvalidOperationException($"Unsupported field kind {kind}.");
            }
        }
        using var doc = JsonDocument.Parse(buffer.WrittenMemory);
        return doc.RootElement.Clone();
    }

    internal void Seal() => m_closed = true;

    internal void Retire()
    {
        m_closed = true;
        foreach (var desc in m_ids.Values)
            desc.Retire();
        m_ids.Clear();
    }
}

public sealed partial class Entity
{
    public IReadOnlyList<EntityScriptData> Scripts { get; private set; } = Array.Empty<EntityScriptData>();

    internal void InitializeScripts(IEnumerable<EntityScriptData> scripts)
    {
        if (scripts == null)
        {
            Scripts = Array.Empty<EntityScriptData>();
            return;
        }
        var list = new List<EntityScriptData>();
        var seen = new HashSet<string>(StringComparer.Ordinal);
        foreach (var item in scripts)
        {
            if (item == null) continue;
            if (!seen.Add(item.Id))
                throw new SceneFormatException($"Entity '{Id}': duplicate script id '{item.Id}'.");
            list.Add(item);
        }
        Scripts = list.Count == 0 ? Array.Empty<EntityScriptData>() : Array.AsReadOnly(list.ToArray());
    }

    public EntityScriptData FindScript(string id)
    {
        if (string.IsNullOrEmpty(id)) return null;
        for (int i = 0; i < Scripts.Count; ++i)
        {
            if (string.Equals(Scripts[i].Id, id, StringComparison.Ordinal))
                return Scripts[i];
        }
        return null;
    }

    /// <summary>纯数据按脚本 ID 插入/原位替换/移除单条 EntityScriptData（供 Inspector 与增量撤销/重做使用，不依赖注册表）。</summary>
    public void SetRawScript(string id, EntityScriptData record)
    {
        if (string.IsNullOrEmpty(id)) return;
        if (record != null && !string.Equals(record.Id, id, StringComparison.Ordinal))
            throw new ArgumentException($"Script record id '{record.Id}' does not match target id '{id}'.", nameof(record));

        var list = new List<EntityScriptData>(Scripts.Count + 1);
        bool replaced = false;
        for (int i = 0; i < Scripts.Count; ++i)
        {
            var existing = Scripts[i];
            if (string.Equals(existing.Id, id, StringComparison.Ordinal))
            {
                if (record != null) list.Add(record);
                replaced = true;
            }
            else
            {
                list.Add(existing);
            }
        }
        if (!replaced && record != null) list.Add(record);
        Scripts = list.Count == 0 ? Array.Empty<EntityScriptData>() : Array.AsReadOnly(list.ToArray());
    }

    public EntityScriptData AddScript(string id, EntityBehaviorRegistry registry = null, bool enabled = true)
    {
        var descriptor = (registry ?? EntityBehaviorRegistry.Active)?.Find(id)
            ?? throw new InvalidOperationException($"Unknown entity behavior script '{id}'.");
        if (FindScript(id) != null)
            throw new InvalidOperationException($"{Id}: duplicate script '{id}'.");
        var data = descriptor.CreateDefaultData(enabled);
        SetRawScript(id, data);
        return data;
    }

    public bool RemoveScript(string id)
    {
        if (FindScript(id) == null) return false;
        SetRawScript(id, null);
        return true;
    }
}
