"""Generate C# shader records from two linked Slang reflection documents (schema v1)."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def require(condition, path, message):
    if not condition:
        raise ValueError(f"{path}: {message}")


def identifier(name, path):
    require(isinstance(name, str) and re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name),
            path, f"invalid identifier {name!r}")
    return name


def integer(obj, key, path, low=1):
    value = obj.get(key)
    require(type(value) is int and low <= value <= 0x3fffff, path, f"invalid {key} {value!r}")
    return value


def items(obj, key, path):
    values = obj.get(key)
    require(isinstance(values, list) and values, path, f"missing or empty {key}")
    used = set()
    for value in values:
        require(isinstance(value, dict) and isinstance(value.get("type"), dict), path, "missing type")
        name = identifier(value.get("name"), path)
        require(name not in used, path, f"duplicate {name}")
        used.add(name)
        yield value


def parameters(doc, target):
    require(isinstance(doc, dict) and type(doc.get("version")) is int and doc["version"] == 1,
            target, "unsupported layout version")
    require(doc.get("target") == target, target, "wrong target")
    module = doc.get("module")
    require(isinstance(module, str) and module.endswith(".slang"), target, "invalid module")
    layout = doc.get("layout")
    require(isinstance(layout, dict), target, "missing layout")
    result = list(items(layout, "parameters", module))
    for parameter in result:
        block = parameter["type"].get("element")
        require(isinstance(block, dict), parameter["name"], "missing block element")
        occupied = set()
        for field in items(block, "fields", parameter["name"]):
            path = parameter["name"] + "." + field["name"]
            kind = field["type"].get("kind")
            if kind not in ("resource", "sampler", "constantBuffer"):
                # Ordinary data, nested blocks and resource arrays have no
                # single legacy slot. Their logical paths come from targetLayout.
                continue
            slots = field.get("bindings")
            require(isinstance(slots, list) and len(slots) == 1 and isinstance(slots[0], dict),
                    path, "expected a single resource binding")
            slot = slots[0]
            category = "descriptorTableSlot" if target == "spirv" else (
                "samplerState" if kind == "sampler" else "constantBuffer" if kind == "constantBuffer"
                else "unorderedAccess" if field["type"].get("access") != "read" else "shaderResource")
            require(slot.get("category") == category and integer(slot, "count", path) == 1,
                    path, f"expected one {category}")
            location = (category, integer(slot, "space", path, 0), integer(slot, "slot", path, 0))
            require(location not in occupied, path, f"duplicate binding {location}")
            occupied.add(location)
    return result


# Report the first *field* difference before enclosing struct sizes. Physical register
# mappings belong to their own backend and aren't embedded in the generated class.
def compare(a, b, path):
    if type(a) is type(b) is dict:
        ignore = {"alignment", "bindings", "containerBindings", "elementBindings"}
        order = ("name", "kind", "offset", "fields", "type", "element")
        keys = (a.keys() | b.keys()) - ignore
        for key in [k for k in order if k in keys] + sorted(keys.difference(order)):
            require(key in a and key in b, path, f"missing {key} on one target")
            compare(a[key], b[key], f"{path}.{key}")
    elif type(a) is type(b) is list:
        require(len(a) == len(b), path, "different counts")
        for i, (left, right) in enumerate(zip(a, b)):
            label = left.get("name", i) if isinstance(left, dict) else i
            compare(left, right, f"{path}.{label}")
    else:
        require(type(a) is type(b) and a == b, path, f"spirv={a!r} dxil={b!r}")


def member_names(fields, owner, reserved):
    used = {owner, *reserved}
    for field in fields:
        name = field["name"]
        member = name[0].upper() + name[1:]
        require(member not in used, owner, f"conflicting member {member}")
        used.add(member)
        yield field, member


def logical_layout_key(element):
    """Mirror ParameterLayout::Writer's parameter-v1 logical field order, even for reordered JSON."""
    order = ("kind", "name", "size", "stride", "offset", "semantic", "semanticIndex", "type",
             "scalar", "rows", "columns", "major", "fields", "length", "access", "resource",
             "dimension", "resultScalar", "resultColumns", "arrayed", "multisampled", "shadow",
             "elementStride", "elementOffset", "element")

    def logical(value):
        if isinstance(value, list):
            return [logical(item) for item in value]
        if isinstance(value, dict):
            result = {key: logical(value[key]) for key in order if key in value}
            if (value.get("resource") == "texture" and value.get("resultScalar") == "float32"
                    and value.get("resultColumns") == 4):
                del result["resultScalar"], result["resultColumns"]  # parameter-v1 default
            return result
        return value

    contract = logical(element)
    del contract["name"]  # A top-level block may be renamed without changing its layout.
    encoded = "parameter-v1:" + json.dumps(contract, ensure_ascii=False, separators=(",", ":"))
    key = 14695981039346656037
    for byte in encoded.encode("utf8"):
        key = ((key ^ byte) * 1099511628211) & 0xffffffffffffffff
    return key or 1


class Generator:
    def __init__(self, class_name):
        self.declarations = {}
        self.names = {"Gfx", "Matrix4x4", "Vector2", "Vector3", "Vector4",
                      "StructLayout", "LayoutKind", "FieldOffset", "InlineArray", "ShaderReference",
                      "StructLayoutAttribute", "FieldOffsetAttribute", "InlineArrayAttribute"}
        require(class_name not in self.names, class_name, "reserved class name")
        self.names.add(class_name)

    def declare(self, name, body):
        require(name not in self.names, name, "reserved type name")
        text = "\n".join(body)
        require(name not in self.declarations or self.declarations[name] == text,
                name, "conflicting type declarations")
        self.declarations[name] = text

    def value(self, node, path, prefix):
        require(isinstance(node, dict), path, "missing data type")
        kind = node.get("kind")
        size = integer(node, "size", path)
        stride = integer(node, "stride", path)
        require(size % 4 == 0 and stride >= size and stride % 4 == 0, path, "invalid size/stride")
        if kind == "struct":
            return self.record(node, path), size
        if kind == "array":
            count = integer(node, "length", path)
            step = integer(node, "elementStride", path)
            element, width = self.value(node.get("element"), path + "[]", prefix + "Item")
            require(step >= width and step % 4 == 0 and count * step == size, path, "invalid array stride")
            name = prefix + "Array"
            self.declare(name + "Item", [
                f"    [StructLayout(LayoutKind.Explicit, Size = {step})]",
                f"    public struct @{name}Item", "    {",
                f"        [FieldOffset(0)] public {element} Value;", "    }"])
            self.declare(name, [
                f"    [InlineArray({count})]", f"    public struct @{name}", "    {",
                f"        private @{name}Item _first;", "    }"])
            return "@" + name, size

        scalar = node.get("scalar")
        rows, columns = integer(node, "rows", path), integer(node, "columns", path)
        require(size == rows * columns * 4, path, "incorrect scalar/vector/matrix size")
        if kind == "scalar" and rows == columns == 1:
            names = {"float32": "float", "int32": "int", "uint32": "uint"}
            require(scalar in names, path, f"unsupported scalar {scalar}")
            return names[scalar], size
        if kind == "vector" and scalar == "float32" and rows == 1 and 2 <= columns <= 4:
            return f"Vector{columns}", size
        if kind == "matrix" and scalar == "float32" and rows == columns == 4:
            require(node.get("major") in ("row", "column"), path, "invalid matrix major")
            return "Matrix4x4", size
        raise ValueError(f"{path}: unsupported {kind} ({scalar}, {rows}x{columns})")

    def record(self, node, path):
        name = identifier(node.get("name"), path)
        require(name not in ("Create", "Stride"), path, f"reserved record name {name}")
        size = node["size"]
        fields = items(node, "fields", path)
        lines = [f"    [StructLayout(LayoutKind.Explicit, Size = {size})]",
                 f"    public struct @{name}", "    {", f"        public const int Stride = {size};"]
        arguments, assignments = [], []
        end = 0
        for field, member in member_names(fields, name, ("Create", "Stride")):
            raw = field["name"]
            where = f"{path}.{raw}"
            offset = integer(field, "offset", where, 0)
            data = field["type"]
            cs, width = self.value(data, where, name + member)
            require(offset % 4 == 0 and end <= offset <= size - width, where, "overlap or invalid offset")
            end = offset + width
            lines.append(f"        [FieldOffset({offset})] public {cs} @{member};")
            arguments.append(f"{cs} @{raw}")
            expr = f"@{raw}"
            if data["kind"] == "matrix" and data["major"] == "row":
                expr = f"global::System.Numerics.Matrix4x4.Transpose({expr})"
            assignments.append(f"            @{member} = {expr},")
        lines += ["", f"        public static @{name} Create({', '.join(arguments)}) => new()",
                  "        {", *assignments, "        };", "    }"]
        self.declare(name, lines)
        return "@" + name

    def resource(self, node, path):
        if node.get("kind") == "sampler" and node.get("access") == "none":
            return "TextureSamplerDescriptor", "SetSampler"
        require(node.get("kind") == "resource" and node.get("access") == "read",
                path, "expected read-only resource")
        if node.get("resource") == "texture" and node.get("dimension") == "2d":
            require(isinstance(node.get("resultScalar"), str) and 1 <= integer(node, "resultColumns", path) <= 4,
                    path, "missing or invalid texture result type, re-export both targets")
            return "GPUTexture", "SetImage"
        require(node.get("resource") == "structuredBuffer", path, "unsupported resource")
        element = node.get("element")
        require(isinstance(element, dict) and element.get("kind") == "struct", path, "expected struct element")
        _, size = self.value(element, path, "")
        require(integer(node, "elementStride", path) == element["stride"] == size,
                path, "elementStride differs from record size")
        return "BufferHandle", "SetBuffer"

    def block(self, parameter):
        raw = parameter["name"]
        block = parameter["type"]
        node = block.get("element")
        require(block.get("kind") == "parameterBlock" and isinstance(node, dict)
                and node.get("kind") == "struct", raw, "expected ParameterBlock of struct")
        name = identifier(node.get("name"), raw)
        key = block.get("layoutKey")
        require(type(key) is int and 0 < key < 2**64, raw, "missing or invalid layoutKey, re-export both targets")
        lines = [f"    public readonly struct @{name}", "    {",
                 f'        public const string Name = "{raw}";',
                 f'        public const string TypeName = "{name}";',
                 f'        public const ulong LayoutKey = 0x{key:016x}UL;']
        calls = []
        fields = items(node, "fields", raw)
        reserved = ("Name", "TypeName", "Create", "CreateForType", "LayoutKey", "Binding", "ValidateLayout")
        require(name not in reserved, name, "reserved block name")
        for field, member in member_names(fields, name, reserved):
            field_name = field["name"]
            cs, setter = self.resource(field["type"], f"{raw}.{field_name}")
            lines.append(f"        public required Gfx.{cs} @{member} {{ get; init; }}")
            calls.append(f'                    value.{setter}("{field_name}", resources.@{member}, 0);')
        lines += ["", "        public Gfx.ShaderStruct Create(Gfx.CRenderBackend device, string library) =>",
                  "            CreateForType(device, new ShaderReference(library, TypeName));",
                  "", "        public Gfx.ShaderStruct CreateForType(Gfx.CRenderBackend device, ShaderReference type) =>",
                  "            new Binding(device, type).Create(this);",
                  "", "        public static void ValidateLayout(ShaderReference type, ulong actual)",
                  "        {",
                  "            if (actual == LayoutKey) return;",
                  '            var action = actual == 0 ? "Reimport the shader library." : "Regenerate shader parameters.";',
                  '            throw new global::System.InvalidOperationException(',
                  '                $"Shader layout mismatch {type} ({Name}): expected {LayoutKey:x16}, actual {actual:x16}. {action}");',
                  "        }", "",
                  "        public sealed class Binding", "        {",
                  "            private readonly Gfx.CRenderBackend device;",
                  "            private readonly string qualifiedName;", "",
                  "            public Binding(Gfx.CRenderBackend device, ShaderReference type)",
                  "            {", "                this.device = device;",
                  "                qualifiedName = type.ToString();",
                  "                ValidateLayout(type, device.FindShaderStructData(qualifiedName)?.m_ParameterLayoutKey ?? 0);",
                  "            }", "",
                  f"            public Gfx.ShaderStruct Create(in @{name} resources)",
                  "            {", "                var value = device.CreateShaderStruct(qualifiedName);",
                  "                try", "                {", *calls, "                    return value;",
                  "                }", "                catch", "                {", "                    value.Dispose();",
                  "                    throw;", "                }", "            }", "        }", "    }"]
        require(key == logical_layout_key(node), raw, "layoutKey disagrees with the reflected fields, re-export both targets")
        self.declare(name, lines)


def generate_class(spirv, dxil, class_name, layouts):
    first = parameters(spirv, "spirv")
    second = parameters(dxil, "dxil")
    compare(spirv["module"], dxil["module"], "module")
    compare(first, second, spirv["module"])
    generator = Generator(identifier(class_name, "class"))
    for parameter in first:
        generator.block(parameter)
        block = parameter["type"]
        name, key = block["element"]["name"], block["layoutKey"]
        other_key, other_module = layouts.setdefault(name, (key, spirv["module"]))
        require(key == other_key, spirv["module"], f"conflicting layout for {name} in {other_module}")
    return "\n".join((f"internal static class @{class_name}", "{",
                      "\n\n".join(generator.declarations.values()), "}"))


def legacy_value(node):
    kind = node["kind"]
    if kind == "struct":
        return all(legacy_value(f["type"]) for f in node["fields"])
    if kind == "array":
        return (node["element"]["kind"] != "matrix" and node["elementStride"] * node["length"] == node["size"]
                and legacy_value(node["element"]))
    if kind == "scalar":
        return node["scalar"] in ("float32", "int32", "uint32")
    return node.get("scalar") == "float32" and (
        kind == "vector" and 2 <= node["columns"] <= 4 or kind == "matrix" and node["rows"] == node["columns"] == 4)


def legacy_binding(node):
    if node["kind"] == "sampler":
        return True
    if node["kind"] != "resource" or node["access"] != "read":
        return False
    if node["resource"] == "texture":
        return node["dimension"] == "2d"
    data = node.get("element", {})
    return (data.get("kind") == "struct" and data["size"] == data["stride"] == node["elementStride"]
            and legacy_value(data))


def generate_library(namespace, modules):
    """Keep the legacy factories for modules representable by one CLR layout."""
    modules = list(modules)
    legacy, translated = [], []
    for name, spirv, dxil in modules:
        first, second = parameters(spirv, "spirv"), parameters(dxil, "dxil")
        compare(spirv["module"], dxil["module"], "module")
        try:
            compare(first, second, spirv["module"])
        except ValueError as difference:
            # A modified legacy projection is not proof of a real target difference.
            for group in (first, second):
                for p in group:
                    desc = p["type"]
                    if desc["kind"] == "parameterBlock":
                        require(desc.get("layoutKey") == logical_layout_key(desc["element"]),
                                p["name"], f"layoutKey disagrees with fields: {difference}")
            translated.append((name, spirv, dxil))
        else:
            simple = all(p["type"]["kind"] == "parameterBlock" and
                         all(legacy_binding(f["type"]) for f in p["type"]["element"]["fields"]) for p in first)
            (legacy if simple else translated).append((name, spirv, dxil))
    legacy_code = legacy_library(namespace, legacy) if legacy else ""
    if not __package__:
        sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
    from CodeGen import typed_cs, typed_model
    typed_model.build(modules)  # Includes cross-module name and usage checks.
    if not translated:
        return legacy_code
    contents = typed_cs.generate(namespace, typed_model.build(translated), [name for name, _, _ in legacy])
    if not legacy:
        return contents
    return legacy_code + "\n" + contents.split(";\n", 1)[1]


def legacy_library(namespace, modules):
    ns = ".".join("@" + identifier(part, "namespace") for part in namespace.split("."))
    layouts, classes = {}, {}
    for name, spirv, dxil in modules:
        require(name not in classes, name, "duplicate class")
        classes[name] = generate_class(spirv, dxil, name, layouts)
    require(classes, namespace, "no shader modules")
    return "\n".join((
        "// <auto-generated />", "#nullable enable",
        "using global::System.Numerics;",
        "using global::System.Runtime.CompilerServices;",
        "using global::System.Runtime.InteropServices;",
        "using global::Scripting.Managed;",
        "using Gfx = global::Scripting.Generated.Bindings.GraphicsBackend;",
        "", f"namespace {ns};", "", "\n\n".join(classes[k] for k in sorted(classes)), ""))


def generate(spirv, dxil, namespace, class_name):
    return generate_library(namespace, [(class_name, spirv, dxil)])


def reflect_pair(compiler, root, module):
    """Compile both targets from source. An interrupted compile cannot reuse an old document."""
    compiler = compiler.resolve()
    with tempfile.TemporaryDirectory(prefix="shader-codegen-") as work:
        documents = []
        for target in ("spirv", "dxil"):
            path = Path(work) / (target + ".json")
            subprocess.run([compiler, "--reflect", target, root.resolve(), module, path],
                           cwd=compiler.parent, check=True, timeout=90)
            doc = json.loads(path.read_bytes())
            require(isinstance(doc, dict) and doc.get("module") == module, target, "unexpected module")
            documents.append(doc)
        return documents


def write_if_changed(output, content):
    data = content.encode("utf-8")
    if output.exists() and output.read_bytes() == data:
        return
    output.parent.mkdir(parents=True, exist_ok=True)
    file = tempfile.NamedTemporaryFile(dir=output.parent, delete=False)
    temp = Path(file.name)
    try:
        with file:
            file.write(data)
        os.replace(temp, output)
    finally:
        temp.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--spirv", required=True, type=Path)
    parser.add_argument("--dxil", required=True, type=Path)
    parser.add_argument("--namespace", required=True)
    parser.add_argument("--class-name", required=True)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        inputs = (args.spirv, args.dxil)
        require(all(args.output.resolve() != p.resolve() for p in inputs), args.output, "would overwrite input")
        docs = [json.loads(p.read_bytes()) for p in inputs]
        content = generate(*docs, args.namespace, args.class_name)
        write_if_changed(args.output, content)
    except (ValueError, OSError, TypeError, RecursionError, KeyError, IndexError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
