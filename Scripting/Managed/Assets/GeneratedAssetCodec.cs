using System;
using System.Buffers;
using System.Collections.Generic;
using System.Text.Json;
using System.Linq;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets;

[AttributeUsage(AttributeTargets.Class, Inherited = false)]
public sealed class AssetTypeAttribute : Attribute
{
    public AssetTypeAttribute(string id) { Id = id; }
    public string Id { get; }
    public int Version { get; set; } = 1;
    public string Extension { get; set; }
}

[AttributeUsage(AttributeTargets.Class, Inherited = false)]
public sealed class CreateAssetMenuAttribute(string path) : Attribute
{
    public string Path { get; } = path;
    public string Icon { get; set; }
}

// Generated readers start on the value's first token and finish on its last token.
public delegate T AssetReader<T>(ref Utf8JsonReader reader);

public abstract class GeneratedAssetCodec
{
    internal GeneratedAssetCodec(string id, int version, string extension, string menu, string icon)
    {
        Id = id;
        Version = version;
        Extension = extension;
        Menu = menu;
        Icon = icon;
    }
    public string Extension { get; }
    public string Menu { get; }
    public string Icon { get; }
    public string Id { get; }
    public int Version { get; }
    public IReadOnlyList<AssetField> Fields { get; private protected init; } = Array.Empty<AssetField>();
    public abstract byte[] WithField(ReadOnlySpan<byte> bytes, string key, JsonElement input);
    internal abstract ResourceBase Read(ref Utf8JsonReader reader);
    internal abstract ResourceBase CreateValue();
    internal abstract Type ValueType { get; }
    /// <summary>Stable registered type ID for game data in the current script version.</summary>
    public static string IdFor<T>() where T : ResourceBase => IdFor(typeof(T));

    internal static string IdFor(Type type)
    {
        lock (Catalog)
        {
            var all = staged ?? active;
            var codec = all?.Values.FirstOrDefault(c => c.ValueType == type)
                ?? Catalog.Values.FirstOrDefault(c => c.ValueType == type);
            return codec?.Id ?? throw new InvalidOperationException($"未登记的引用类型 {type.Name}");
        }
    }

    internal abstract System.Reflection.Assembly ResourceAssembly { get; }

    private static readonly Dictionary<string, GeneratedAssetCodec> Catalog = new(StringComparer.Ordinal);
    private static Dictionary<string, GeneratedAssetCodec> active;
    [ThreadStatic] private static Dictionary<string, GeneratedAssetCodec> staged;

    internal static IDisposable Stage(Dictionary<string, GeneratedAssetCodec> entries)
    {
        var scope = new RegistrationScope(staged);
        staged = entries;
        return scope;
    }

    private sealed class RegistrationScope(Dictionary<string, GeneratedAssetCodec> previous) : IDisposable
    {
        public void Dispose() => staged = previous;
    }

    internal static void Activate(Dictionary<string, GeneratedAssetCodec> entries)
    {
        lock (Catalog)
        {
            active = entries;
            generation++;
        }
    }

    internal static bool HasRegisteredExtension(string normalizedExtension)
    {
        if (string.IsNullOrEmpty(normalizedExtension)) return false;
        lock (Catalog)
        {
            foreach (var c in Catalog.Values)
            {
                if (c.Extension != null && string.Equals(c.Extension, normalizedExtension, StringComparison.OrdinalIgnoreCase))
                    return true;
            }
            var scoped = staged ?? active;
            if (scoped != null)
            {
                foreach (var c in scoped.Values)
                {
                    if (c.Extension != null && string.Equals(c.Extension, normalizedExtension, StringComparison.OrdinalIgnoreCase))
                        return true;
                }
            }
            return false;
        }
    }

    private static long generation;
    internal static (string Generation, GeneratedAssetCodec[] Items, string[] Extensions) MenuSnapshot()
    {
        lock (Catalog)
        {
            var all = active == null ? Catalog.Values.AsEnumerable() : Catalog.Values.Concat(active.Values);
            return (generation.ToString(System.Globalization.CultureInfo.InvariantCulture),
                all.Where(c => c.Menu != null).OrderBy(c => c.Menu, StringComparer.Ordinal).ToArray(),
                all.Select(c => c.Extension).Where(e => e != null).Distinct(StringComparer.OrdinalIgnoreCase)
                    .OrderBy(e => e, StringComparer.Ordinal).ToArray());
        }
    }

    public static void Register(params GeneratedAssetCodec[] codecs)
    {
        lock (Catalog)
        {
            var incoming = new HashSet<string>(StringComparer.Ordinal);
            var menus = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            bool publish = false;
            foreach (var codec in codecs)
            {
                if (Cascaded.Contracts.AssetMenuContract.Error(codec.Extension, codec.Menu, codec.Icon,
                    codec.Menu != null || codec.Icon != null) is string error)
                    throw new InvalidOperationException($"Asset {codec.Id}: {error}");
                bool shared = GameAssembly.OwnedCodecs(codec.ResourceAssembly) == null;
                publish |= shared || (staged == null && active != null);
                if (codec.Menu != null)
                {
                    bool Match(GeneratedAssetCodec item) => string.Equals(item.Menu, codec.Menu, StringComparison.OrdinalIgnoreCase);
                    if (!menus.Add(codec.Menu) || Catalog.Values.Any(Match) || (staged ?? active)?.Values.Any(Match) == true ||
                        (shared && active?.Values.Any(Match) == true))
                        throw new InvalidOperationException($"Duplicate menu '{codec.Menu}' for '{codec.Id}'.");
                }
                if ((shared && active?.ContainsKey(codec.Id) == true) || !incoming.Add(codec.Id) || Find(codec.Id) != null || codec.Id == SceneAsset.TypeName ||
                    codec.Id == MeshFactory.TypeName || codec.Id == Texture2DFactory.TypeName ||
                    codec.Id == SkeletonFactory.TypeName || codec.Id == AnimationClipFactory.TypeName)
                    throw new InvalidOperationException($"Duplicate asset type '{codec.Id}'.");
            }
            foreach (var codec in codecs)
                (GameAssembly.OwnedCodecs(codec.ResourceAssembly) ?? Catalog).Add(codec.Id, codec);
            if (publish) generation++;
        }
    }

    internal static GeneratedAssetCodec Find(string id)
    {
        lock (Catalog) return (staged ?? active)?.GetValueOrDefault(id) ?? Catalog.GetValueOrDefault(id);
    }

    public static ResourceBase Decode(ReadOnlySpan<byte> bytes, string path) => Decode(bytes, path, out _);

    internal static ResourceBase Decode(ReadOnlySpan<byte> bytes, string path, out GeneratedAssetCodec codec) =>
        ReadEnvelope(bytes, path, out codec, true);

    internal static GeneratedAssetCodec ReadHeader(ReadOnlySpan<byte> bytes, string path)
    {
        ReadEnvelope(bytes, path, out var codec, false);
        return codec;
    }

    private static ResourceBase ReadEnvelope(ReadOnlySpan<byte> bytes, string path, out GeneratedAssetCodec codec, bool decode)
    {
        try
        {
            if (bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
                bytes = bytes[3..];
            // Remember the data slice so a type header appearing after it works without a DOM.
            var reader = new Utf8JsonReader(bytes);
            if (!reader.Read() || reader.TokenType != JsonTokenType.StartObject) throw new JsonException("Expected asset object.");
            string id = null;
            int? version = null;
            string assetGuid = null;
            int start = -1, end = -1;
            while (reader.Read() && reader.TokenType == JsonTokenType.PropertyName)
            {
                string key = reader.GetString();
                if (!reader.Read()) throw new JsonException("Missing envelope value.");
                switch (key)
                {
                    case "type" when id == null:
                        id = reader.GetString() ?? throw new JsonException("Null type.");
                        break;
                    case "version" when version == null:
                        version = reader.GetInt32();
                        break;
                    case "assetGuid" when assetGuid == null:
                        if (reader.TokenType != JsonTokenType.String ||
                            !AssetMeta.TryNormalizeGuid(reader.GetString(), out assetGuid))
                            throw new JsonException("Invalid assetGuid.");
                        break;
                    case "data" when start < 0:
                        start = checked((int)reader.TokenStartIndex);
                        reader.Skip();
                        end = checked((int)reader.BytesConsumed);
                        break;
                    default: throw new JsonException($"Unexpected or duplicate envelope member '{key}'.");
                }
            }
            if (reader.TokenType != JsonTokenType.EndObject || reader.Read() || id == null || version == null || start < 0)
                throw new JsonException("Invalid or incomplete asset envelope.");
            codec = Find(id) ?? throw new JsonException($"Unknown asset type '{id}'.");
            if (codec.Version != version)
                throw new JsonException($"Unsupported version {version} for '{id}', expected {codec.Version}.");
            // Listing a directory must not invoke game constructors or setters.
            if (!decode) return null;
            var data = new Utf8JsonReader(bytes[start..end]);
            data.Read();
            return codec.Read(ref data) ?? throw new JsonException("Null asset data.");
        }
        catch (Exception ex) when (ex is JsonException or FormatException or InvalidOperationException or OverflowException)
        {
            throw new AssetFormatException(path, ex.Message, ex);
        }
    }
}

public sealed class GeneratedAssetCodec<T> : GeneratedAssetCodec where T : ResourceBase, new()
{
    private readonly AssetReader<T> read;
    private readonly Action<Utf8JsonWriter, T> write;

    public GeneratedAssetCodec(string id, int version, AssetReader<T> read, Action<Utf8JsonWriter, T> write)
        : this(id, version, read, write, null, null, null) { }

    public GeneratedAssetCodec(string id, int version, AssetReader<T> read, Action<Utf8JsonWriter, T> write,
        string extension, string menu, string icon)
        : base(id, version, extension, menu, icon) { this.read = read; this.write = write; }

    private readonly AssetSetter<T> apply;
    public GeneratedAssetCodec(string id, int version, AssetReader<T> read, Action<Utf8JsonWriter, T> write,
        string extension, string menu, string icon, AssetField[] fields, AssetSetter<T> setter)
        : this(id, version, read, write, extension, menu, icon)
    {
        Fields = Array.AsReadOnly(fields);
        apply = setter;
    }

    public override byte[] WithField(ReadOnlySpan<byte> bytes, string key, JsonElement input)
    {
        var root = Decode(bytes, key, out var actual);
        if (actual != this || apply == null) throw new AssetFormatException(key, "Stale or read-only codec.");
        var field = Fields.FirstOrDefault(f => f.Key == key) ?? throw new AssetFormatException(key, "Unknown field.");
        string preservedGuid = AssetMeta.TryReadHeaderGuid(bytes, out string existingGuid, out _) ? existingGuid : null;
        try
        {
            if (field.Kind == AssetFieldKind.Enum && !field.Choices.Any(c => c.Number == input.GetRawText()))
                throw new JsonException("Undefined enum value.");
            var reader = new Utf8JsonReader(System.Text.Encoding.UTF8.GetBytes(input.GetRawText()));
            reader.Read();
            apply((T)root, key, ref reader);
            if (reader.Read()) throw new JsonException("Unexpected input.");
            return Encode((T)root, preservedGuid);
        }
        catch (Exception ex) when (ex is JsonException or FormatException or InvalidOperationException or ArgumentException)
        {
            throw new AssetFormatException(key, ex.Message, ex);
        }
    }

    public byte[] Encode(T value) => Encode(value, null);

    public byte[] Encode(T value, string assetGuid)
    {
        ArgumentNullException.ThrowIfNull(value);
        var buffer = new ArrayBufferWriter<byte>();
        using var writer = new Utf8JsonWriter(buffer);
        writer.WriteStartObject();
        writer.WriteString("type", Id);
        writer.WriteNumber("version", Version);
        if (!string.IsNullOrEmpty(assetGuid))
            writer.WriteString("assetGuid", AssetMeta.NormalizeGuid(assetGuid));
        writer.WritePropertyName("data");
        write(writer, value);
        writer.WriteEndObject();
        writer.Flush();
        return buffer.WrittenSpan.ToArray();
    }

    internal override ResourceBase Read(ref Utf8JsonReader reader) => read(ref reader);
    internal override ResourceBase CreateValue() => new T();
    internal override Type ValueType => typeof(T);
    internal override System.Reflection.Assembly ResourceAssembly => typeof(T).Assembly;
}
