using System;
using System.Buffers;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Numerics;
using System.Text.Json;

namespace Scripting.Managed.Scene;

[AttributeUsage(AttributeTargets.Struct, Inherited = false)]
public sealed class SceneComponentAttribute(string id) : Attribute
{
    public string Id { get; } = id;
    public int Version { get; set; } = 1;
}

public interface IProjectSceneComponents
{
    void RegisterSceneComponents(SceneComponentRegistry registry);
}

/// <summary>One table per script version. The project explicitly chooses which generated manifests to install.</summary>
public sealed partial class SceneComponentRegistry
{
    private readonly Dictionary<string, SceneComponentCodec> ids = new(StringComparer.Ordinal);
    private readonly Dictionary<Type, SceneComponentCodec> types = new();
    private bool closed;

    public static SceneComponentRegistry Active => GameAssembly.Components;
    public static SceneComponentRegistry Current => Active ??
        throw new InvalidOperationException("No active project components.");
    public IReadOnlyCollection<SceneComponentCodec> Items => ids.Values;
    public SceneComponentCodec Find(string id) => ids.GetValueOrDefault(id);
    public SceneComponentCodec<T> Get<T>() where T : struct =>
        types.GetValueOrDefault(typeof(T)) as SceneComponentCodec<T> ??
        throw new InvalidOperationException($"Unregistered scene component {typeof(T)}.");

    public void Register<T>(SceneComponentCodec<T> codec) where T : struct
    {
        if (closed) throw new InvalidOperationException("Component registration closed.");
        ArgumentNullException.ThrowIfNull(codec);
        if (string.IsNullOrWhiteSpace(codec.Id) || codec.Id.Trim() != codec.Id || codec.Id.Any(char.IsControl) ||
            codec.Version < 1)
            throw new InvalidOperationException($"Invalid scene component identity in {codec.Provider}.");
        if (ids.TryGetValue(codec.Id, out var other))
            throw new InvalidOperationException($"Duplicate component '{codec.Id}' from {other.Provider} and {codec.Provider}.");
        if (types.ContainsKey(typeof(T))) throw new InvalidOperationException($"Duplicate component type {typeof(T)}.");
        codec.CreateDefault();
        types.Add(typeof(T), codec);
        ids.Add(codec.Id, codec);
    }

    internal void Seal() => closed = true;
    internal void Retire()
    {
        closed = true;
        ids.Clear();
        types.Clear();
        groups.Clear();
    }
}

public enum FieldKind { Boolean, Int32, Single, Enum, Vector3, Reference, String }

public sealed record FieldDescription(string Key, FieldKind Kind, IReadOnlyList<string> Options, string ReferenceType = null);

public abstract class SceneComponentCodec
{
    internal SceneComponentCodec(string id, int version, string provider, FieldDescription[] fields)
    {
        Id = id;
        Version = version;
        Provider = provider;
        Fields = Array.AsReadOnly(fields);
    }

    public string Id { get; }
    public int Version { get; }
    public string Provider { get; }
    public IReadOnlyList<FieldDescription> Fields { get; }
    internal abstract bool Equivalent(JsonElement before, JsonElement after);
    public abstract byte[] DefaultData();
    public abstract void Validate(JsonElement data);
    public abstract byte[] WithField(JsonElement data, string field, JsonElement value);
}

/// <summary>Typed accessors and JSON primitives are bound by the generated manifest.</summary>
public sealed class SceneComponentCodec<T> : SceneComponentCodec where T : struct
{
    private readonly Func<T> create;
    private readonly Dictionary<string, ComponentField<T>> fields;
    public SceneComponentCodec(string id, int version, string provider, Func<T> create, params ComponentField<T>[] fields)
        : base(id, version, provider, fields.Select(f => f.Description).ToArray())
    {
        this.create = create;
        this.fields = fields.ToDictionary(f => f.Description.Key, StringComparer.Ordinal);
    }

    private InvalidDataException Bad(string field, string reason) => new($"{Id}.{field}: {reason}");

    private ComponentField<T> Field(string key) =>
        fields.GetValueOrDefault(key) ?? throw Bad(key, "Unknown field.");

    public T CreateDefault()
    {
        T value = create();
        Encode(value);
        return value;
    }

    internal override bool Equivalent(JsonElement before, JsonElement after)
    {
        var left = Decode(before);
        var right = Decode(after);
        foreach (var field in fields.Values)
            if (!field.Equivalent(left, right)) return false;
        return true;
    }
    public override byte[] DefaultData() => Encode(create());
    public override void Validate(JsonElement data) => Decode(data);

    public T Decode(JsonElement data)
    {
        if (data.ValueKind != JsonValueKind.Object) throw Bad("data", "Expected object.");
        var seen = new HashSet<string>(StringComparer.Ordinal);
        T value = create();
        foreach (var entry in data.EnumerateObject())
        {
            if (!seen.Add(entry.Name)) throw Bad(entry.Name, "Duplicate field.");
            value = Apply(value, entry.Name, entry.Value);
        }
        foreach (string key in fields.Keys)
            if (!seen.Contains(key)) throw Bad(key, "Missing field.");
        return value;
    }

    private T Apply(T component, string key, JsonElement json)
    {
        var field = Field(key);
        try { return field.Read(component, json); }
        catch (Exception e) when (e is JsonException or FormatException or InvalidOperationException or OverflowException)
        { throw Bad(key, e.Message); }
    }

    public override byte[] WithField(JsonElement data, string field, JsonElement value) =>
        Encode(Apply(Decode(data), field, value));

    private ComponentField<T, V> Typed<V>(string key) =>
        Field(key) as ComponentField<T, V> ?? throw Bad(key, "Incorrect field type.");

    public V Get<V>(T value, string field) => Typed<V>(field).Get(value);

    public T With<V>(T value, string field, V replacement)
    {
        T updated = Typed<V>(field).Set(value, replacement);
        Encode(updated);
        return updated;
    }

    public byte[] Encode(T value)
    {
        var buffer = new ArrayBufferWriter<byte>();
        using var writer = new Utf8JsonWriter(buffer);
        writer.WriteStartObject();
        foreach (var (key, field) in fields)
        {
            writer.WritePropertyName(key);
            try { field.Write(writer, value); }
            catch (Exception e) when (e is JsonException or ArgumentException or InvalidOperationException)
            { throw Bad(key, e.Message); }
        }
        writer.WriteEndObject();
        writer.Flush();
        return buffer.WrittenSpan.ToArray();
    }
}

public abstract class ComponentField<T>
{
    internal ComponentField(FieldDescription description) => Description = description;
    internal FieldDescription Description { get; }
    internal abstract bool Equivalent(T left, T right);
    internal abstract T Read(T value, JsonElement json);
    internal abstract void Write(Utf8JsonWriter writer, T value);
}

public sealed class ComponentField<T,V> : ComponentField<T>
{
    internal readonly Func<T,V> Get;
    internal readonly Func<T,V,T> Set;
    private readonly FieldFormat<V> format;

    public ComponentField(string key, FieldFormat<V> format, Func<T,V> get, Func<T,V,T> set)
        : base(new(key, format.Kind, format.Options, format.ReferenceType)) => (this.format, Get, Set) = (format, get, set);

    internal override bool Equivalent(T left, T right) => EqualityComparer<V>.Default.Equals(Get(left), Get(right));
    internal override T Read(T value, JsonElement json) => Set(value, format.Read(json));
    internal override void Write(Utf8JsonWriter writer, T value) => format.Write(writer, Get(value));
}

public sealed class FieldFormat<V>
{
    internal string ReferenceType { get; init; }
    internal FieldKind Kind { get; }
    internal IReadOnlyList<string> Options { get; }
    internal Func<JsonElement,V> Read { get; }
    internal Action<Utf8JsonWriter,V> Write { get; }
    internal FieldFormat(FieldKind kind, Func<JsonElement,V> read, Action<Utf8JsonWriter,V> write,
        params string[] options) => (Kind, Read, Write, Options) = (kind, read, write, Array.AsReadOnly(options));
}

public static class FieldFormats
{
    public static FieldFormat<Assets.AssetRef<T>> Reference<T>(string id)
        where T : global::Scripting.Generated.Bindings.ResourceManagement.ResourceBase =>
        new(FieldKind.Reference, j => Assets.AssetRef<T>.FromKey(j.GetString()), (w,v) => w.WriteStringValue(v.Key))
        { ReferenceType = id };

    public static readonly FieldFormat<bool> Boolean = new(FieldKind.Boolean, j => j.GetBoolean(), (w,v) => w.WriteBooleanValue(v));
    public static readonly FieldFormat<int> Int32 = new(FieldKind.Int32, j => j.GetInt32(), (w,v) => w.WriteNumberValue(v));
    public static readonly FieldFormat<float> Single = new(FieldKind.Single, Finite, (w,v) => w.WriteNumberValue(v));
    public static readonly FieldFormat<string> String = new(FieldKind.String,
        j => j.ValueKind == JsonValueKind.Null ? string.Empty
            : j.ValueKind == JsonValueKind.String ? (j.GetString() ?? string.Empty)
            : throw new JsonException("Expected string."),
        (w, v) => w.WriteStringValue(v ?? string.Empty));

    private static float Finite(JsonElement j)
    {
        float n = j.GetSingle();
        return float.IsFinite(n) ? n : throw new JsonException("Expected finite float.");
    }

    public static readonly FieldFormat<Vector3> Vector3 = new(FieldKind.Vector3,
        j => j.GetArrayLength() == 3 ? new(Finite(j[0]), Finite(j[1]), Finite(j[2])) :
            throw new JsonException("Expected XYZ."),
        (w,v) => {
            w.WriteStartArray();
            w.WriteNumberValue(v.X);
            w.WriteNumberValue(v.Y);
            w.WriteNumberValue(v.Z);
            w.WriteEndArray();
        });

    public static FieldFormat<V> Enum<V>(params (string Name, V Value)[] entries) where V : struct, Enum
    {
        var names = entries.ToDictionary(e => e.Name, e => e.Value, StringComparer.Ordinal);
        var values = entries.ToDictionary(e => e.Value, e => e.Name);
        return new(FieldKind.Enum, j => j.GetString() is string key && names.TryGetValue(key, out V value)
            ? value : throw new JsonException("Unknown enum name."),
            (w,v) => w.WriteStringValue(values.TryGetValue(v, out string name)
                ? name : throw new JsonException("Undefined enum value.")), names.Keys.ToArray());
    }
}
