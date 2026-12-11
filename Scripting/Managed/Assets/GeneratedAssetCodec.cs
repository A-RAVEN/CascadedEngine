using System;
using System.Buffers;
using System.Collections.Generic;
using System.Text.Json;
using Scripting.Generated.Bindings.ResourceManagement;

namespace Scripting.Managed.Assets;

[AttributeUsage(AttributeTargets.Class, Inherited = false)]
public sealed class AssetTypeAttribute : Attribute
{
    public AssetTypeAttribute(string id) { Id = id; }
    public string Id { get; }
    public int Version { get; set; } = 1;
}

// Generated readers start on the value's first token and finish on its last token.
public delegate T AssetReader<T>(ref Utf8JsonReader reader);

public abstract class GeneratedAssetCodec
{
    internal GeneratedAssetCodec(string id, int version) { Id = id; Version = version; }
    public string Id { get; }
    public int Version { get; }
    internal abstract ResourceBase Read(ref Utf8JsonReader reader);
    internal abstract ResourceBase CreateValue();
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
        lock (Catalog) active = entries;
    }

    public static void Register(params GeneratedAssetCodec[] codecs)
    {
        lock (Catalog)
        {
            var incoming = new HashSet<string>(StringComparer.Ordinal);
            foreach (var codec in codecs)
            {
                bool shared = GameAssembly.OwnedCodecs(codec.ResourceAssembly) == null;
                if ((shared && active?.ContainsKey(codec.Id) == true) || !incoming.Add(codec.Id) || Find(codec.Id) != null || codec.Id == SceneAsset.TypeName ||
                    codec.Id == MeshFactory.TypeName || codec.Id == Texture2DFactory.TypeName)
                    throw new InvalidOperationException($"Duplicate asset type '{codec.Id}'.");
            }
            foreach (var codec in codecs)
                (GameAssembly.OwnedCodecs(codec.ResourceAssembly) ?? Catalog).Add(codec.Id, codec);
        }
    }

    internal static GeneratedAssetCodec Find(string id)
    {
        lock (Catalog) return (staged ?? active)?.GetValueOrDefault(id) ?? Catalog.GetValueOrDefault(id);
    }

    public static ResourceBase Decode(ReadOnlySpan<byte> bytes, string path) => Decode(bytes, path, out _);

    internal static ResourceBase Decode(ReadOnlySpan<byte> bytes, string path, out GeneratedAssetCodec codec)
    {
        try
        {
            // Remember the data slice so a type header appearing after it works without a DOM.
            var reader = new Utf8JsonReader(bytes);
            if (!reader.Read() || reader.TokenType != JsonTokenType.StartObject) throw new JsonException("Expected asset object.");
            string id = null;
            int? version = null;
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
        : base(id, version) { this.read = read; this.write = write; }

    public byte[] Encode(T value)
    {
        ArgumentNullException.ThrowIfNull(value);
        var buffer = new ArrayBufferWriter<byte>();
        using var writer = new Utf8JsonWriter(buffer);
        writer.WriteStartObject();
        writer.WriteString("type", Id);
        writer.WriteNumber("version", Version);
        writer.WritePropertyName("data");
        write(writer, value);
        writer.WriteEndObject();
        writer.Flush();
        return buffer.WrittenSpan.ToArray();
    }

    internal override ResourceBase Read(ref Utf8JsonReader reader) => read(ref reader);
    internal override ResourceBase CreateValue() => new T();
    internal override System.Reflection.Assembly ResourceAssembly => typeof(T).Assembly;
}
