using System;
using System.Collections.Generic;
using System.Text.Json;

namespace Scripting.Managed.Assets;

[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class ColorAttribute : Attribute { }

[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class RangeAttribute(double minimum, double maximum) : Attribute
{
    public double Minimum { get; } = minimum;
    public double Maximum { get; } = maximum;
}

public enum AssetFieldKind
{
    Boolean, Int32, Single, String, Enum, Vector2, Vector3, Vector4, Color3, Color4, Object, Collection, ReadOnly, Reference
}

public sealed record AssetChoice(string Name, string Number);

public sealed class AssetField(string key, AssetFieldKind kind, double? minimum, double? maximum, AssetChoice[] choices, string referenceType = null)
{
    public string Key { get; } = key;
    public string ReferenceType { get; } = referenceType;
    public AssetFieldKind Kind { get; } = kind;
    public double? Minimum { get; } = minimum;
    public double? Maximum { get; } = maximum;
    public IReadOnlyList<AssetChoice> Choices { get; } = Array.AsReadOnly(choices ?? Array.Empty<AssetChoice>());
}

public delegate void AssetSetter<T>(T target, string key, ref Utf8JsonReader value);
