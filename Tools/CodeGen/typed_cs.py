"""Emit managed shader accessors from the shared logical declaration tree."""
import base64
import json
import re
from textwrap import indent


GFX = "global::Scripting.Generated.Bindings.GraphicsBackend"
SHADER = GFX + ".ShaderStruct"
OBJECT_MEMBERS = {"Equals", "ReferenceEquals", "GetHashCode", "GetType", "ToString",
                  "MemberwiseClone", "Finalize"}
ROOT_MEMBERS = {"Create", "Dispose", "DeclarationId", "_contract", "_instance",
                "_target", "_prefix"}

# Managed type, logical component width and BinaryPrimitives writer suffix.
SCALARS = {
    "int8": ("sbyte", 1, None), "uint8": ("byte", 1, None),
    "int16": ("short", 2, "Int16"), "uint16": ("ushort", 2, "UInt16"),
    "int32": ("int", 4, "Int32"), "uint32": ("uint", 4, "UInt32"),
    "int64": ("long", 8, "Int64"), "uint64": ("ulong", 8, "UInt64"),
    "float16": ("global::System.Half", 2, "Half"),
    "float32": ("float", 4, "Single"), "float64": ("double", 8, "Double"),
    "bool": ("bool", 4, "UInt32"),
}


def identifier(raw):
    if not re.fullmatch(r"[A-Za-z_][A-Za-z_0-9]*", raw):
        raise ValueError(f"invalid C# identifier {raw!r}")
    return raw


def pascal(raw):
    return identifier(raw)[0].upper() + raw[1:]


def reserve(used, name, path):
    if name in used:
        raise ValueError(f"{path}: conflicting member {name}")
    used.add(name)


def declaration(header, members):
    return header + "\n{\n" + indent("\n\n".join(members), "    ") + "\n}"


def value_shape(node, scalar):
    """Use named components even for shapes without a System.Numerics type."""
    rows, cols = node.rows, node.columns
    if not (1 <= rows <= 4 and 1 <= cols <= 4):
        raise ValueError(f"{node.path}: unsupported dimensions {rows}x{cols}")
    if rows == cols == 1:
        return scalar, [""]
    if node.kind == "vector" and rows == 1:
        names = list("XYZW"[:cols])
        if scalar == "float":
            return f"global::System.Numerics.Vector{cols}", names
    elif node.kind == "matrix":
        names = [f"M{i+1}{j+1}" for i in range(rows) for j in range(cols)]
        if scalar == "float" and rows == cols == 4:
            return "global::System.Numerics.Matrix4x4", names
    else:
        raise ValueError(f"{node.path}: invalid {node.kind} dimensions {rows}x{cols}")
    return "(" + ", ".join(f"{scalar} {name}" for name in names) + ")", names


def numeric(node, member, path):
    if node.scalar not in SCALARS:
        raise ValueError(f"{node.path}: unsupported scalar {node.scalar!r}")
    scalar, width, suffix = SCALARS[node.scalar]
    cs, names = value_shape(node, scalar)
    read = f'target.ReadLogical(path, "{node.scalar}", i)'
    if node.scalar.startswith("float"):
        bits = {2: "ushort", 4: "uint", 8: "ulong"}[width]
        read = f"global::System.BitConverter.UInt{8*width}BitsTo{suffix}(unchecked(({bits}){read}))"
    elif scalar == "bool":
        read = f"{read} != 0"
    else:
        read = f"unchecked(({scalar}){read})"
    result = ", ".join(f"Read({i})" for i in range(len(names)))
    if len(names) > 1:
        result = ("" if cs.startswith("(") else "new") + f"({result})"

    # Pack each component in logical row order. No CLR struct padding, target
    # stride or matrix-major convention crosses the public binding boundary.
    if width == 1:
        write = "data[offset] = unchecked((byte)v)"
    else:
        arg = "v ? 1u : 0u" if scalar == "bool" else "v"
        write = (f"global::System.Buffers.Binary.BinaryPrimitives.Write{suffix}LittleEndian("
                 f"new global::System.Span<byte>(data, offset, {width}), {arg})")
    calls = "\n".join(f"        Write({i*width}, value{'.' + name if name else ''});"
                      for i, name in enumerate(names))
    return f"""public {cs} {member}
{{
    get
    {{
        var target = _target;
        var path = {path};
        {scalar} Read(uint i) => {read};
        return {result};
    }}
    set
    {{
        var target = _target;
        var path = {path};
        var data = new byte[{width * len(names)}];
        void Write(int offset, {scalar} v) => {write};
{calls}
        target.WriteLogical(path, "{node.scalar}", data);
    }}
}}"""


def resource(node, member, path):
    if node.kind == "sampler":
        cs, method, arg = "TextureSamplerDescriptor", "SetSampler", "value"
    elif node.resource == "texture":
        cs, method, arg = "GPUTexture", "SetImage", "value"
    elif node.resource == "structuredBuffer":
        cs, method = "GPUBuffer", "SetBuffer"
        arg = (f"{GFX}.BufferHandle.FromGPUBuffer(value ?? "
               "throw new global::System.ArgumentNullException(nameof(value)))")
    else:
        raise ValueError(f"{node.path}: unsupported resource {node.resource!r}")
    return f"""public {GFX}.{cs} {member}
{{
    set => _target.{method}({path}, {arg}, 0);
}}"""


def element(node):
    if len(node.children) != 1:
        raise ValueError(f"{node.path}: expected one {node.kind} element")
    return node.children[0]


def members(node, owner, reserved):
    used = OBJECT_MEMBERS | reserved | {owner, "_target", "_prefix", "_parent", "_"}
    if node.kind == "array":
        if not 0 < node.length <= 0x7fffffff:
            raise ValueError(f"{node.path}: invalid C# array length {node.length}")
        yield f"""public int Length => {node.length};

private string _element(int index)
{{
    if (index < 0 || index >= Length)
        throw new global::System.ArgumentOutOfRangeException(nameof(index));
    return _prefix + index.ToString(global::System.Globalization.CultureInfo.InvariantCulture);
}}"""
        yield from accessor(element(node), owner, used, None)
    elif node.kind == "struct":
        for ordinal, child in enumerate(node.children):
            yield from accessor(child, owner, used, ordinal)
    else:
        raise ValueError(f"{node.path}: expected struct or array")


def accessor(node, owner, used, ordinal):
    indexed = ordinal is None
    if indexed:
        member, view, path = "this[int index]", owner + "Item", "_element(index)"
    else:
        name = pascal(node.name)
        reserve(used, name, node.path)
        member, view, path = "@" + name, name + "View", f'_prefix + "{ordinal}:{node.name}"'
    while node.kind in ("constantBuffer", "parameterBlock"):
        node = element(node)
    if node.kind in ("scalar", "vector", "matrix"):
        yield numeric(node, member, path)
    elif node.kind in ("resource", "sampler"):
        yield resource(node, member, path)
    elif node.kind in ("struct", "array"):
        # A nested type named like a containing view hides the type used in
        # the parent field and constructor. Keep the enclosing name reserved.
        while view in used:
            view += "View"
        reserve(used, view, node.path)
        args = ", index" if indexed else ""
        params = ", int index" if indexed else ""
        yield f"public @{view} {member} => new(this{args});"
        # The containing type alone determines a child's prefix. Even callers
        # in this assembly cannot pass in an arbitrary path or a native lease.
        state = f"""private readonly @{owner} _parent;
private readonly string _prefix;
private {SHADER} _target => _parent._target;

internal @{view}(@{owner} parent{params})
{{
    _ = parent._target;
    _parent = parent;
    _prefix = parent.{path} + "/";
}}"""
        yield declaration(f"public sealed class @{view}", [state, *members(node, view, {owner})])
    else:
        raise ValueError(f"{node.path}: unsupported node {node.kind!r}")


def contract_field(name, data):
    encoded = base64.b64encode(data).decode("ascii")
    contract = " +\n    ".join(json.dumps(encoded[i:i+112]) for i in range(0, len(encoded), 112))
    return f"""private static readonly byte[] {name} = global::System.Convert.FromBase64String(
    {contract});"""


def block(module, item, name, writers):
    root = item.root
    state = f"""public const string DeclarationId = {json.dumps(item.id)};
{contract_field("_contract", item.logical)}
private {SHADER}? _instance;
private {SHADER} _target => _instance ?? throw new global::System.ObjectDisposedException(nameof(@{name}));
private string _prefix => "#";

private @{name}({SHADER} instance) => _instance = instance;

public static @{name} Create({GFX}.CRenderBackend device, string library) =>
    new(device.CreateDeclaredShaderStruct(library + {json.dumps('::' + root.typeName)},
        {json.dumps(module.path)}, {json.dumps(root.path)}, _contract));

public static implicit operator {SHADER}(@{name} value)
{{
    global::System.ArgumentNullException.ThrowIfNull(value);
    var target = value._target;
    target.ValidateComplete();
    return target;
}}

public void Dispose()
{{
    var target = _instance;
    _instance = null;
    target?.Dispose();
}}"""
    reserved = ROOT_MEMBERS | OBJECT_MEMBERS | {name}
    factories = list(writers.factories(item, reserved))
    return declaration(f"public sealed class @{name} : global::System.IDisposable",
                       [state, *factories, *members(root, name, reserved)])


def generate(namespace, modules, reserved_classes=()):
    from .writer_cs import Writers

    ns = ".".join("@" + identifier(part) for part in namespace.split("."))
    lines = ["// <auto-generated />", "#nullable enable", "", f"namespace {ns};"]
    classes = set(reserved_classes)
    writers = Writers(ns, modules, classes)
    for body in writers.declarations():
        lines.extend(["", body])
    for module in sorted(modules, key=lambda m: m.name):
        owner = identifier(module.name)
        reserve(classes, owner, module.path)
        used = OBJECT_MEMBERS | ROOT_MEMBERS | {owner}
        blocks = []
        for item in sorted(module.blocks, key=lambda b: b.name):
            name = pascal(item.name)
            reserve(used, name, item.root.path)
            blocks.append(block(module, item, name, writers))
        lines.extend(["", declaration(f"public static class @{owner}", blocks)])
    return "\n".join(lines) + "\n"
