using System;
using System.Collections.Generic;
using System.Collections.Immutable;
using System.Linq;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.CSharp.Syntax;

namespace Cascaded.AssetGenerator;

[Generator(LanguageNames.CSharp)]
public sealed class AssetGenerator : IIncrementalGenerator
{
    private const string Attribute = "Scripting.Managed.Assets.AssetTypeAttribute";
    private static readonly DiagnosticDescriptor Invalid = new("CAAS001", "Invalid asset declaration",
        "{0}", "Assets", DiagnosticSeverity.Error, true);

    public void Initialize(IncrementalGeneratorInitializationContext context)
    {
        var roots = context.SyntaxProvider.ForAttributeWithMetadataName(Attribute,
            static (_, _) => true, static (source, _) => (INamedTypeSymbol)source.TargetSymbol);
        context.RegisterSourceOutput(roots.Collect(), Generate);
    }

    private static void Generate(SourceProductionContext output, ImmutableArray<INamedTypeSymbol> roots)
    {
        var used = new Dictionary<string, INamedTypeSymbol>(StringComparer.Ordinal);
        var descriptors = new List<string>();
        var menus = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var root in roots.OrderBy(TypeName, StringComparer.Ordinal))
        {
            var attribute = root.GetAttributes().First(a => a.AttributeClass?.ToDisplayString() == Attribute);
            var id = attribute.ConstructorArguments.FirstOrDefault().Value as string;
            int version = (int?)attribute.NamedArguments.FirstOrDefault(k => k.Key == "Version").Value.Value ?? 1;
            try
            {
                if (string.IsNullOrWhiteSpace(id) || id != id.Trim() || id.Any(char.IsControl) || version < 1)
                    throw new SchemaError(root, "Expected a nonempty stable ID and a positive Version.");
                if (id == "Mesh" || id == "Texture2D" || id == "Skeleton" || id == "AnimationClip")
                    throw new SchemaError(root, $"Asset type ID '{id}' is already used by a binary asset.");
                if (used.TryGetValue(id, out var previous))
                    throw new SchemaError(root, $"Duplicate asset type ID '{id}', already declared on {previous}.");
                used.Add(id, root);
                if (root.TypeKind != TypeKind.Class || root.IsRecord || root.IsAbstract ||
                    root.Arity != 0 || !IsPartial(root))
                    throw new SchemaError(root, "Asset root must be a non-generic partial class.");
                for (var owner = root; owner != null; owner = owner.ContainingType)
                {
                    if (owner.Arity != 0 || owner.IsFileLocal || !IsPartial(owner) ||
                        (owner.DeclaredAccessibility != Accessibility.Public && owner.DeclaredAccessibility != Accessibility.Internal))
                        throw new SchemaError(owner, $"'{owner}' must be an accessible, non-generic partial type.");
                }
                foreach (string reserved in new[] { "AssetFields", "GeneratedCodec", "Serialize" })
                    if (root.GetMembers(reserved).FirstOrDefault() is { } member)
                        throw new SchemaError(member, $"'{reserved}' is supplied by the asset generator.");
                if (!root.InstanceConstructors.Any(c => c.Parameters.Length == 0 && c.DeclaredAccessibility == Accessibility.Public))
                    throw new SchemaError(root, "Asset root requires a public parameterless constructor.");
                string extension = attribute.NamedArguments.FirstOrDefault(k => k.Key == "Extension").Value.Value as string;
                var menuAttribute = root.GetAttributes().FirstOrDefault(a =>
                    a.AttributeClass?.ToDisplayString() == "Scripting.Managed.Assets.CreateAssetMenuAttribute");
                string menu = menuAttribute?.ConstructorArguments.FirstOrDefault().Value as string;
                string icon = menuAttribute?.NamedArguments.FirstOrDefault(k => k.Key == "Icon").Value.Value as string;
                if (Cascaded.Contracts.AssetMenuContract.Error(extension, menu, icon, menuAttribute != null) is string message)
                    throw new SchemaError(root, message);
                if (menuAttribute != null)
                {
                    if (!menus.Add(menu)) throw new SchemaError(root, $"Duplicate menu '{menu}'.");
                }
                var schema = new Schema(root);
                string name = root.ToDisplayString();
                output.AddSource(name + ".Asset.g.cs", AssetEmitter.Emit(schema, id, version, extension, menu, icon));
                descriptors.Add(TypeName(root) + ".GeneratedCodec");
            }
            catch (SchemaError e)
            {
                output.ReportDiagnostic(Diagnostic.Create(Invalid, e.Symbol.Locations.FirstOrDefault(),
                    $"Asset {root.ToDisplayString()}: {e.Message}"));
            }
        }
        if (descriptors.Count != 0)
            output.AddSource("Cascaded.AssetCatalog.g.cs",
                "// <auto-generated/>\ninternal static class CascadedGeneratedAssetCatalog {\n" +
                "    [global::System.Runtime.CompilerServices.ModuleInitializer]\n" +
                "    internal static void Install() => global::Scripting.Managed.Assets.GeneratedAssetCodec.Register(\n        " +
                string.Join(",\n        ", descriptors) + ");\n}\n");
    }

    internal static string TypeName(ITypeSymbol t) => t.ToDisplayString(SymbolDisplayFormat.FullyQualifiedFormat);
    private static bool IsPartial(INamedTypeSymbol type) => type.DeclaringSyntaxReferences.Any(r =>
        r.GetSyntax() is TypeDeclarationSyntax t && t.Modifiers.Any(SyntaxKind.PartialKeyword));
}

internal sealed class SchemaError(ISymbol symbol, string message) : Exception(message)
{
    internal ISymbol Symbol { get; } = symbol;
}

internal sealed class Shape
{
    internal ITypeSymbol Type;
    internal int Index;
    internal string Scalar;
    internal Shape Element;
    internal bool Array;
    internal bool Enum;
    internal int Vector;
    internal string Reference;
    internal readonly List<AssetMember> Members = new();
}

internal sealed class AssetMember
{
    internal string Name;
    internal Shape Data;
    internal bool Color;
    internal double? Minimum, Maximum;

    internal AssetMember(ISymbol member, Shape data)
    {
        Name = member.Name;
        Data = data;
        foreach (var a in member.GetAttributes())
        {
            switch (a.AttributeClass?.ToDisplayString())
            {
                case "Scripting.Managed.Assets.ColorAttribute":
                    if (data.Vector is not (3 or 4)) throw new SchemaError(member, $"{Name}: Color requires Vector3 or Vector4.");
                    Color = true;
                    break;
                case "Scripting.Managed.Assets.RangeAttribute":
                    if (data.Enum || data.Scalar is not ("Single" or "Int32") ||
                        a.ConstructorArguments.Length != 2 || a.ConstructorArguments[0].Value is not double lo ||
                        a.ConstructorArguments[1].Value is not double hi || !(lo < hi) ||
                        (data.Scalar == "Int32" ? lo < int.MinValue || hi > int.MaxValue ||
                            (int)lo != lo || (int)hi != hi :
                            lo < -float.MaxValue || hi > float.MaxValue || !((float)lo < (float)hi)))
                        throw new SchemaError(member, $"{Name}: Range requires increasing finite bounds for int or float.");
                    Minimum = data.Scalar == "Single" ? (float)lo : lo;
                    Maximum = data.Scalar == "Single" ? (float)hi : hi;
                    break;
            }
        }
    }
}

internal sealed class Schema
{
    internal readonly INamedTypeSymbol Root;
    internal readonly List<Shape> Shapes = new();
    private readonly Dictionary<ITypeSymbol, Shape> known = new(SymbolEqualityComparer.Default);
    private readonly HashSet<ITypeSymbol> active = new(SymbolEqualityComparer.Default);

    internal Schema(INamedTypeSymbol root)
    {
        Root = root;
        Visit(root, root);
    }

    internal static string ReferenceTarget(ITypeSymbol type, ISymbol source)
    {
        if (type is not INamedTypeSymbol symbol ||
            symbol.OriginalDefinition.ToDisplayString() != "Scripting.Managed.Assets.AssetRef<T>") return null;
        var target = symbol.TypeArguments[0];
        string targetName = target.ToDisplayString();
        if (targetName == "Scripting.Managed.Assets.Texture2D") return "Texture2D";
        if (targetName == "Scripting.Managed.Assets.Mesh") return "Mesh";
        if (targetName == "Scripting.Managed.Assets.Skeleton") return "Skeleton";
        if (targetName == "Scripting.Managed.Assets.AnimationClip") return "AnimationClip";
        var attr = target.GetAttributes().FirstOrDefault(a =>
            a.AttributeClass?.ToDisplayString() == "Scripting.Managed.Assets.AssetTypeAttribute");
        return attr?.ConstructorArguments.FirstOrDefault().Value as string ??
            throw new SchemaError(source, $"Unsupported AssetRef target {target}.");
    }

    private Shape Visit(ITypeSymbol type, ISymbol source)
    {
        if (active.Contains(type)) throw Error(source, "recursive data type");
        if (known.TryGetValue(type, out var found)) return found;
        var shape = new Shape { Type = type, Index = Shapes.Count };
        Shapes.Add(shape);
        known.Add(type, shape);
        active.Add(type);
        if (ReferenceTarget(type, source) is { } target)
            shape.Reference = target;
        else if (type.ToDisplayString() is "System.Numerics.Vector2" or "System.Numerics.Vector3" or "System.Numerics.Vector4")
            shape.Vector = type.Name[type.Name.Length - 1] - '0';
        else if (type.TypeKind == TypeKind.Enum)
        {
            shape.Enum = true;
            shape.Scalar = Scalar(((INamedTypeSymbol)type).EnumUnderlyingType.SpecialType);
        }
        else if (type is IArrayTypeSymbol array && array.IsSZArray)
        {
            shape.Array = true;
            shape.Element = Visit(array.ElementType, source);
        }
        else if (type is INamedTypeSymbol list &&
            list.OriginalDefinition.ToDisplayString() == "System.Collections.Generic.List<T>")
            shape.Element = Visit(list.TypeArguments[0], source);
        else if ((shape.Scalar = Scalar(type.SpecialType)) == null)
        {
            if (type is not INamedTypeSymbol data || data.Arity != 0 ||
                (data.TypeKind != TypeKind.Struct && data.TypeKind != TypeKind.Class) ||
                data.IsAbstract || data.IsRefLikeType || data.IsFileLocal ||
                data.SpecialType != SpecialType.None || data.ContainingNamespace.ToDisplayString().Split('.')[0] == "System" ||
                (data.TypeKind == TypeKind.Class && data.BaseType?.SpecialType != SpecialType.System_Object))
                throw Error(source, $"unsupported data type {type}");
            if (data.TypeKind == TypeKind.Class && !data.InstanceConstructors.Any(c =>
                c.Parameters.Length == 0 && Accessible(c)))
                throw Error(source, $"missing accessible parameterless constructor on {type}");
            foreach (var member in data.GetMembers().OrderBy(m => m.Name, StringComparer.Ordinal))
            {
                if (member.IsStatic || member.IsImplicitlyDeclared || member.DeclaredAccessibility != Accessibility.Public)
                    continue;
                ITypeSymbol memberType;
                if (member is IFieldSymbol f && !f.IsReadOnly && !f.IsFixedSizeBuffer && !f.IsRequired)
                    memberType = f.Type;
                else if (member is IPropertySymbol p && !p.IsIndexer && !p.IsRequired && !p.ReturnsByRef &&
                    p.GetMethod?.DeclaredAccessibility == Accessibility.Public &&
                    p.SetMethod?.DeclaredAccessibility == Accessibility.Public && !p.SetMethod.IsInitOnly)
                    memberType = p.Type;
                else if (member is IFieldSymbol or IPropertySymbol or IEventSymbol)
                    throw Error(member, "expected a public readable and writable instance data member");
                else continue;
                shape.Members.Add(new AssetMember(member, Visit(memberType, member)));
            }
        }
        active.Remove(type);
        return shape;
    }

    private bool Accessible(ISymbol s) => s.DeclaredAccessibility == Accessibility.Public ||
        (s.DeclaredAccessibility == Accessibility.Internal && SymbolEqualityComparer.Default.Equals(s.ContainingAssembly, Root.ContainingAssembly));

    private static SchemaError Error(ISymbol s, string reason) => new(s, $"{s.ToDisplayString()}: {reason}.");

    internal static string Scalar(SpecialType type) => type switch
    {
        SpecialType.System_Boolean => "Boolean", SpecialType.System_String => "String",
        SpecialType.System_Byte => "Byte", SpecialType.System_SByte => "SByte",
        SpecialType.System_Int16 => "Int16", SpecialType.System_UInt16 => "UInt16",
        SpecialType.System_Int32 => "Int32", SpecialType.System_UInt32 => "UInt32",
        SpecialType.System_Int64 => "Int64", SpecialType.System_UInt64 => "UInt64",
        SpecialType.System_Single => "Single", SpecialType.System_Double => "Double",
        _ => null
    };
}
