"""Emit packed logical records, batch writers and typed buffer factories for C#."""
import json
from textwrap import indent

from .typed_cs import (GFX, OBJECT_MEMBERS, SCALARS, contract_field, declaration,
                       identifier, pascal, reserve)
from .writer_model import WIDTH


INTEROP = "global::System.Runtime.InteropServices"
COMPILER = "global::System.Runtime.CompilerServices"
BINARY = "global::System.Buffers.Binary.BinaryPrimitives"
PACKED = f"[{INTEROP}.StructLayout({INTEROP}.LayoutKind.Sequential, Pack = 1)]"


def transform(node):
    return node.kind == "matrix" and node.scalar == "float32" and node.rows == node.columns == 4


def component(node, value, r, c):
    if node.kind == "scalar":
        return value
    if transform(node):
        # Apply the row-vector -> column-vector convention exactly once.
        # With column-major storage this produces the original CPU byte order.
        return f"{value}.M{c+1}{r+1}"
    if node.kind == "vector" and node.scalar == "float32" and node.columns >= 2:
        return value + "." + "XYZW"[c]
    return f"{value}[{r * node.columns + c}]"


def stores(node, target, value, offset=0, indices=()):
    """Keep fixed offsets constant and emit a bounded loop for each array axis."""
    raw = node.physical[target]
    if node.kind == "struct":
        for field in node.children:
            yield from stores(field, target, f"{value}.@{pascal(field.name)}",
                              offset + field.offset(target), indices)
        return
    if node.kind == "array":
        index = f"j{len(indices)}"
        terms = (*indices, f'{index} * {raw["elementStride"]}')
        body = stores(node.children[0], target, f"{value}[{index}]", offset, terms)
        yield declaration(f"for (int {index} = 0; {index} < {node.length}; ++{index})",
                          ["\n".join(body)])
        return

    width = WIDTH[node.scalar]
    suffix = SCALARS[node.scalar][2]
    for r in range(node.rows):
        for c in range(node.columns):
            relative = c * width
            if node.kind == "matrix":
                outer, inner = (c, r) if raw["major"] == "column" else (r, c)
                relative = outer * raw["matrixStride"] + inner * width
            address = " + ".join((str(offset + relative), *indices))
            arg = component(node, value, r, c)
            if node.scalar == "bool":
                arg = f"{arg} ? 1u : 0u"
            if width == 1:
                yield f"record[{address}] = unchecked((byte)({arg}));"
            else:
                yield f"{BINARY}.Write{suffix}LittleEndian(record.Slice({address}, {width}), {arg});"


def batch(writer, cs):
    step = writer.stride
    header = (f"internal static void {writer.name}(global::System.ReadOnlySpan<{cs}> records, "
              "global::System.Span<byte> destination)")
    guard = f"""if (destination.Length != checked(records.Length * {step}))
    throw new global::System.ArgumentException("Incorrect shader upload size.", nameof(destination));"""
    if writer.direct:
        body = f"""if (!global::System.BitConverter.IsLittleEndian || {COMPILER}.Unsafe.SizeOf<{cs}>() != {step})
    throw new global::System.PlatformNotSupportedException("Incompatible CPU record representation.");
{INTEROP}.MemoryMarshal.AsBytes(records).CopyTo(destination);"""
    else:
        writes = "\n".join(stores(writer.node, writer.target, "value"))
        body = f"""destination.Clear();
for (int i = 0; i < records.Length; ++i)
{{
    ref readonly var value = ref records[i];
    var record = destination.Slice(i * {step}, {step});
{indent(writes, "    ")}
}}"""
    return declaration(header, [guard, body])


class Writers:
    def __init__(self, namespace, modules, classes):
        self.ns = f"global::{namespace}."
        self.library = identifier(modules[0].name)
        self.owner = "ShaderWriters_" + self.library
        self.classes = classes
        self.types = {}
        self.methods = {}
        for module in modules:
            for block in module.blocks:
                for site in block.sites:
                    cs = self.value(site.node)
                    for w in site.writers.values():
                        if w.name not in self.methods:
                            self.methods[w.name] = batch(w, cs)

    def declarations(self):
        yield from self.types.values()
        if self.methods:
            reserve(self.classes, self.owner, self.library)
            yield declaration(f"internal static class {self.owner}", self.methods.values())

    def inline(self, shape, count, element):
        name = f"Shader{shape}_{self.library}"
        key = ("inline", name)
        if key not in self.types:
            reserve(self.classes, name, self.library)
            self.types[key] = f"""[{COMPILER}.InlineArray({count})]
{PACKED}
public struct @{name}<T> where T : unmanaged
{{
    private T _first;
}}"""
        return f"{self.ns}@{name}<{element}>"

    def value(self, node):
        if node.kind == "struct":
            name = identifier(node.typeName)
            key = ("record", name)
            if key not in self.types:
                reserve(self.classes, name, node.path)
                self.types[key] = self.record(node, name)
            return self.ns + "@" + name
        if node.kind == "array":
            return self.inline(f"Array{node.length}", node.length, self.value(node.children[0]))
        scalar = SCALARS[node.scalar][0]
        if node.kind == "scalar":
            return scalar
        if transform(node):
            return "global::System.Numerics.Matrix4x4"
        if node.kind == "vector":
            if scalar == "float" and node.columns >= 2:
                return f"global::System.Numerics.Vector{node.columns}"
            return self.inline(f"Vector{node.columns}", node.columns, scalar)
        return self.inline(f"Matrix{node.rows}x{node.columns}", node.rows * node.columns, scalar)

    def record(self, node, name):
        used = OBJECT_MEMBERS | {name}
        reserve(used, "Create", node.path)
        fields, args, assignments = [], [], []
        for child in node.children:
            member = pascal(child.name)
            reserve(used, member, child.path)
            cs = self.value(child)
            fields.append(f"public {cs} @{member};")
            args.append(f"{cs} @{child.name}")
            assignments.append(f"@{member} = @{child.name},")
        create = declaration(f"public static @{name} Create({', '.join(args)}) => new()",
                             ["\n".join(assignments)]) + ";"
        return declaration(f"{PACKED}\npublic struct @{name}", ["\n".join(fields), create])

    def factories(self, block, reserved):
        layouts = {}
        for site in block.sites:
            if not site.buffer:
                continue
            method = "Create" + identifier(site.name)
            reserve(reserved, method, site.node.path)
            result = f"{GFX}.ShaderBuffer<{self.value(site.node)}>"
            key = json.dumps(site.key)
            cases = []
            # Different reflected alignments can require identical stores. Match
            # every supported physical contract even when the writer is shared.
            choices = dict.fromkeys((w.contract, w.name) for w in site.writers.values())
            for contract, name in choices:
                if contract not in layouts:
                    field = "_bufferLayout" + str(len(layouts))
                    reserve(reserved, field, site.node.path)
                    layouts[contract] = field
                    yield contract_field(field, contract)
                cases.append(f"""if (block.MatchesBufferLayout({key}, {layouts[contract]}))
    return {result}.Create(device, block, {key}, count, {self.ns}{self.owner}.{name});""")
            matches = "\n".join(cases)
            yield f"""public static {result} {method}({GFX}.CRenderBackend device, string library, ulong count)
{{
    using var scene = Create(device, library);
    var block = scene._target;
{indent(matches, "    ")}
    throw new global::System.InvalidOperationException(
        "Shader buffer layout mismatch for {site.key}. Regenerate shader parameters.");
}}"""
