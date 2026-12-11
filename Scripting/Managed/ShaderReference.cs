using System;

namespace Scripting.Managed
{
    public readonly record struct ShaderReference(string Library, string Entry)
    {
        public static ShaderReference Parse(string text)
        {
            ArgumentException.ThrowIfNullOrEmpty(text);
            int split = text.IndexOf("::", StringComparison.Ordinal);
            if (split < 0) return new("Project", text);
            if (split == 0 || split + 2 == text.Length || text.IndexOf("::", split + 2, StringComparison.Ordinal) >= 0)
                throw new FormatException($"Invalid shader reference '{text}'");
            return new(text[..split], text[(split + 2)..]);
        }

        public override string ToString() => Library == "Project" ? Entry : $"{Library}::{Entry}";
    }
}
