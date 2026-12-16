"""Exhaustively check the emitted UTF-8 block on single UTF-16 code units and boundary sequences."""
from pathlib import Path
import subprocess
import tempfile

source = Path("out/build/x64-relWithDebugInfo/codegen/bindings/graphics_backend__GPUGraph.Bindings.cs")
text = source.read_text("utf8")
start = text.index("            string bufferHandleNameText = ")
end = text.index(";\n", text.index("else\n", start)) + 1
code = text[start:end]
assert "Utf8.FromUtf16" in code and "Encoding.UTF8.GetBytes" in code
program = r"""
using System;
using System.Text;

class Coverage
{
    static int cases;
    static void Check(string name)
    {
        var bufferHandle = new { Name = name };
        ENCODE
        if (!bufferHandleNameBytes.SequenceEqual(Encoding.UTF8.GetBytes(name ?? string.Empty)))
            throw new Exception("UTF-8 mismatch at " + cases);
        ++cases;
    }

    static void Main()
    {
        Check(null);
        Check(string.Empty);
        for (int i = 0; i <= char.MaxValue; ++i) Check(new string((char)i, 1));
        foreach (int n in new int[] { 0, 1, 84, 85, 86, 126, 127, 128, 129, 250, 251, 252, 253, 254, 255, 256, 257, 4096 })
            foreach (char fill in new char[] { 'a', '\0', 'ß', '中', '\ud800', '\udc00' })
                foreach (string suffix in new string[] { "", "\ud800", "\udc00", "\ud800\ud800\udc00",
                    "\udc00\ud800\udc00", "🌏", "🌏\0a", "中" })
                    Check(new string(fill, n) + suffix);
        Check(new string('x', 1 << 20));
        Console.WriteLine("Exact UTF-8 byte matches: " + cases);
    }
}
""".replace("ENCODE", code)
with tempfile.TemporaryDirectory(dir="tmp", prefix="handle-utf8-") as folder:
    root = Path(folder)
    (root / "check.csproj").write_text(
        '<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><TargetFramework>net8.0</TargetFramework>'
        '<OutputType>Exe</OutputType><NuGetAudit>false</NuGetAudit></PropertyGroup></Project>', encoding="utf8")
    (root / "Program.cs").write_text(program, encoding="utf8")
    subprocess.run(["dotnet", "run", "-c", "Release", "--project", root], check=True)
