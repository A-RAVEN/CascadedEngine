"""Compare the original bindings with the candidate, permitting only the reviewed name encoding."""
from pathlib import Path
from hashlib import sha256
import json
import re

before = Path("tmp/thread-review/handle-comparison/models")
after = Path("out/build/x64-relWithDebugInfo/codegen/bindings")
files, candidate = [json.loads((d / ".bindings.stamp.json").read_bytes())["products"]
                    for d in (before, after)]
assert files and files.keys() == candidate.keys()
count = 0
pattern = re.compile(r"byte\[\] (\w+)NameBytes = System\.Text\.Encoding\.UTF8\.GetBytes\(\1.Name \?\? string.Empty\);")


def replacement(match):
    n = match[1]
    return (f"string {n}NameText = {n}.Name ?? string.Empty;\n"
            f"            global::System.Span<byte> {n}NameBytes = stackalloc byte[256];\n"
            f"            if ({n}NameText.Length == 0)\n"
            f"                {n}NameBytes = default;\n"
            f"            else if ({n}NameText.Length <= {n}NameBytes.Length &&\n"
            f"                ({n}NameText.Length <= 85 || global::System.Text.Encoding.UTF8.GetByteCount({n}NameText) <= {n}NameBytes.Length) &&\n"
            f"                global::System.Text.Unicode.Utf8.FromUtf16({n}NameText, {n}NameBytes, out _, "
            f"out int {n}NameWritten) == global::System.Buffers.OperationStatus.Done)\n"
            f"                {n}NameBytes = {n}NameBytes.Slice(0, {n}NameWritten);\n"
            f"            else\n"
            f"                {n}NameBytes = global::System.Text.Encoding.UTF8.GetBytes({n}NameText);")


for file in sorted(files):
    new = (after / file).read_bytes()
    assert sha256(new).hexdigest() == candidate[file], file
    if not file.endswith(".Bindings.cs"):
        assert files[file] == candidate[file], file
        continue
    if files[file] == candidate[file] and not (before / file).exists():
        continue
    old = (before / file).read_bytes()
    assert sha256(old).hexdigest() == files[file], file
    expected, n = pattern.subn(replacement, old.decode("utf8"))
    assert new == expected.encode("utf8"), file
    if n:
        print(file, n)
        count += n
assert count == 12, count
print(len(files), "files verified, including all ABI and metadata files")
