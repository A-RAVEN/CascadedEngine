using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Microsoft.CodeAnalysis;
using static Cascaded.AssetGenerator.AssetGenerator;

namespace Cascaded.AssetGenerator;

internal sealed partial class AssetEmitter
{
    private const string Assets = "global::Scripting.Managed.Assets.";
    private static string Number(double? value) => value?.ToString("R", CultureInfo.InvariantCulture) + (value.HasValue ? "D" : "null");

    private void CheckBounds(AssetMember member)
    {
        if (!member.Minimum.HasValue) return;
        string path = "value.@" + member.Name;
        Line($"if (!({path} >= {Number(member.Minimum)} && {path} <= {Number(member.Maximum)})) throw new JsonException(\"{member.Name}: outside Range.\");");
    }

    private static string Kind(AssetMember member)
    {
        var data = member.Data;
        if (data.Element != null) return "Collection";
        if (data.Reference != null) return "Reference";
        if (data.Vector > 0) return (member.Color ? "Color" : "Vector") + data.Vector;
        if (data.Enum) return "Enum";
        return data.Scalar switch
        {
            null => "Object",
            "Single" or "Boolean" or "String" or "Int32" => data.Scalar,
            _ => "ReadOnly"
        };
    }

    private static string Choices(Shape shape)
    {
        if (!shape.Enum) return "null";
        var entries = ((INamedTypeSymbol)shape.Type).GetMembers().OfType<IFieldSymbol>()
            .Where(e => e.HasConstantValue).Select(e =>
                $"new({Literal(e.Name)}, {Literal(Convert.ToString(e.ConstantValue, CultureInfo.InvariantCulture))})");
        return $"new {Assets}AssetChoice[] {{ {string.Join(", ", entries)} }}";
    }

    private void EmitFields(Schema schema)
    {
        var fields = new List<(string Key, AssetMember Leaf, AssetMember[] Parents)>();
        var stack = new List<AssetMember>();
        void Visit(Shape data)
        {
            foreach (var member in data.Members)
            {
                fields.Add((string.Join(".", stack.Select(p => p.Name).Append(member.Name)), member, stack.ToArray()));
                if (member.Data.Members.Count == 0) continue;
                stack.Add(member);
                Visit(member.Data);
                stack.RemoveAt(stack.Count - 1);
            }
        }
        Visit(schema.Shapes[0]);
        Open($"internal static {Assets}AssetField[] Describe() => new {Assets}AssetField[]");
        foreach (var (key, member, _) in fields)
            Line($"new({Literal(key)}, {Assets}AssetFieldKind.{Kind(member)}, {Number(member.Minimum)}, {Number(member.Maximum)}, {Choices(member.Data)}, {(member.Data.Reference == null ? "null" : Literal(member.Data.Reference))}),");
        indent--;
        Line("};");
        Open($"internal static void Apply({TypeName(schema.Root)} root, string key, ref Utf8JsonReader reader)");
        Open("switch (key)");
        foreach (var (key, member, parents) in fields)
        {
            if (Kind(member) is "Collection" or "Object" or "ReadOnly") continue;
            Open($"case {Literal(key)}:");
            string Node(int depth) => depth == 0 ? "root" : "node" + depth;
            for (int i = 0; i < parents.Length; ++i)
            {
                Line($"var {Node(i+1)} = {Node(i)}.@{parents[i].Name};");
                if (parents[i].Data.Type.IsReferenceType)
                    Line($"if ({Node(i+1)} is null) throw new JsonException(\"Missing {parents[i].Name}.\");");
            }
            Line($"{Node(parents.Length)}.@{member.Name} = Read{member.Data.Index}(ref reader);");
            for (int i = parents.Length - 1; i >= 0; --i)
                if (parents[i].Data.Type.IsValueType) Line($"{Node(i)}.@{parents[i].Name} = {Node(i+1)};");
            Line("return;");
            Close();
        }
        Line("default: throw new JsonException($\"Unknown or read-only field '{key}'.\");");
        Close();
        Close();
    }
}
