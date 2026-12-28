using System;
using System.Collections.Generic;
using System.Linq;
using System.Text.Json;
using Scripting.Generated.Bindings.ResourceManagement;
using Scripting.Managed.Assets;

namespace Scripting.Managed.Scene;

public sealed partial class SceneComponentRegistry
{
    public sealed class ReferenceOption
    {
        internal ReferenceOption(string label, SceneComponentCodec codec, Action<string, string> prepare) =>
            (Label, Codec, Prepare) = (label, codec, prepare);
        internal string Label { get; }
        internal SceneComponentCodec Codec { get; }
        internal Action<string, string> Prepare { get; }
        internal FieldDescription Field => Codec.Fields[0];
    }

    internal sealed record Group(string Label, ReferenceOption[] Options)
    {
        internal bool Contains(string id) => Options.Any(o => o.Codec.Id == id);
    }

    private readonly List<Group> groups = new();
    internal IReadOnlyList<Group> ReferenceGroups => groups;
    internal bool Grouped(string id) => groups.Any(g => g.Contains(id));

    /// <summary>Select a generated single-reference component as an Inspector alternative.</summary>
    public ReferenceOption Reference<TComponent, TAsset>(string label) where TComponent : struct where TAsset : ResourceBase
    {
        var codec = Get<TComponent>();
        if (string.IsNullOrWhiteSpace(label) || codec.Fields.Count != 1 ||
            codec.Fields[0].Kind != FieldKind.Reference || codec.Fields[0].ReferenceType != GeneratedAssetCodec.IdFor<TAsset>())
            throw new ArgumentException($"{codec.Id} must have a single reference to {typeof(TAsset).Name}.");
        codec.Get<AssetRef<TAsset>>(codec.CreateDefault(), codec.Fields[0].Key);
        return new(label, codec, (root, key) =>
        {
            var db = AssetDatabase.Current;
            var value = db.Prepare(root, new AssetRef<TAsset>(key));
            using var scope = db.OpenScope();
            if (!scope.TryResolve(scope.Acquire<TAsset>(key), out var actual) || !ReferenceEquals(actual, value))
                throw new InvalidOperationException("引用已失效 " + key);
        });
    }

    public void ExclusiveReferences(string label, params ReferenceOption[] options)
    {
        if (closed) throw new InvalidOperationException("Component registration closed.");
        if (string.IsNullOrWhiteSpace(label) || options == null || options.Length < 2 ||
            options.Any(o => o == null || Find(o.Codec.Id) != o.Codec || Grouped(o.Codec.Id)) ||
            options.Select(o => o.Codec.Id).Distinct().Count() != options.Length ||
            options.Select(o => o.Label).Distinct().Count() != options.Length)
            throw new ArgumentException("Expected distinct reference alternatives from this registry.");
        groups.Add(new(label, options.ToArray()));
    }
}

public sealed partial class Entity
{
    internal bool AssignReference(SceneComponentRegistry.Group group, SceneComponentRegistry.ReferenceOption option,
        string root, JsonElement value)
    {
        var previous = Components.Where(c => group.Contains(c.Id)).ToArray();
        if (previous.Any(c => !group.Options.Any(o => o.Codec.Id == c.Id && o.Codec.Version == c.Version)))
            throw new InvalidOperationException("不兼容的记录只读");
        string key = value.ValueKind == JsonValueKind.Null
            ? null
            : value.ValueKind == JsonValueKind.String
                ? value.GetString()
                : value.ValueKind == JsonValueKind.Object && value.TryGetProperty("path", out var p) && p.ValueKind == JsonValueKind.String
                    ? p.GetString()
                    : throw new InvalidOperationException("引用值格式非法");
        var codec = option.Codec;
        if (key == null) return RemoveComponent(codec);
        using var data = JsonDocument.Parse(codec.DefaultData());
        var next = SceneComponentData.Create(codec, codec.WithField(data.RootElement, option.Field.Key, value));
        codec.Validate(next.Data);
        option.Prepare(root, key);
        if (previous.Length == 1 && previous[0].Id == codec.Id && codec.Equivalent(previous[0].Data, next.Data))
            return false;
        InitializeComponents(Components.Where(c => !group.Contains(c.Id)).Append(next));
        return true;
    }
}
