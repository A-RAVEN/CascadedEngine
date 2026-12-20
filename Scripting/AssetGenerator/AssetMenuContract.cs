using System;
using System.Collections.Generic;
using System.Linq;

// Shared source contract. The compiler and the runtime do not reference each other's assemblies.
namespace Cascaded.Contracts;

internal static class AssetMenuContract
{
    private static readonly HashSet<string> Reserved = new(StringComparer.OrdinalIgnoreCase)
    {
        ".cs", ".csproj", ".slang", ".hlsl", ".hslang", ".shlib", ".dll", ".exe", ".mesh", ".tex",
        ".scene", ".obj", ".res", ".fbx", ".png", ".jpg", ".jpeg", ".hdr", ".bmp", ".tga", ".dds"
    };

    internal static string Error(string extension, string menu, string icon, bool declared)
    {
        if (extension != null && (extension.Length < 2 || !extension.StartsWith(".", StringComparison.Ordinal) ||
            !extension.Skip(1).All(c => char.IsLetterOrDigit(c) || c == '_' || c == '-') ||
            Reserved.Contains(extension)))
            return $"Invalid or reserved Extension '{extension}'.";
        if (declared)
        {
            if (extension == null || string.IsNullOrWhiteSpace(menu) || menu.Any(char.IsControl) ||
                menu.Split('/').Any(s => s.Length == 0 || s.Trim() != s || s == "." || s == ".." || s.Contains("\\")) ||
                (icon != null && (string.IsNullOrWhiteSpace(icon) || icon.Any(char.IsControl))))
                return "CreateAssetMenu requires an Extension and a valid menu and icon.";
        }
        return null;
    }
}
