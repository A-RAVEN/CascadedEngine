"""C++20 field proxies for the shared logical shader declaration model."""
import re
from textwrap import indent


_API = "::graphics_backend::typed_shader::"
_REF = _API + "Reference"
_SCALARS = {
    "bool": "bool", "float16": _API + "HalfBits", "float32": "float", "float64": "double",
    **{f"{sign}int{width}": f"::std::{sign}int{width}_t"
       for sign in ("", "u") for width in (8, 16, 32, 64)},
}
_KEYWORDS = frozenset("""
    alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t
    char16_t char32_t class compl concept const consteval constexpr constinit const_cast
    continue co_await co_return co_yield decltype default delete do double dynamic_cast
    else enum explicit export extern false float for friend goto if inline int long
    mutable namespace new noexcept not not_eq nullptr operator or or_eq private protected
    public register reinterpret_cast requires return short signed sizeof static static_assert
    static_cast struct switch template this thread_local throw true try typedef typeid
    typename union unsigned using virtual void volatile wchar_t while xor xor_eq
""".split())


def _identifier(name, path, used):
    if (not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name) or name in _KEYWORDS
            or "__" in name or re.match(r"_[A-Z]", name)):
        raise ValueError(f"{path}: invalid C++ identifier {name!r}")
    if name in used:
        raise ValueError(f"{path}: conflicting C++ identifier {name!r}")
    used.add(name)
    return name


def _literal(text):
    # Keep UTF-8 bytes independent of the consumer's C++ execution character set.
    if "\0" in text:
        raise ValueError("NUL in shader declaration name")
    return '"' + "".join(chr(b) if 32 <= b < 127 and b not in (34, 92)
                         else f"\\{b:03o}" for b in text.encode("utf-8")) + '"'


def _field_names(node):
    if node.kind != "resource":  # buffer records aren't addressable block members
        for child in node.children:
            yield child.name
            yield from _field_names(child)


class _Block:
    def __init__(self, name, root):
        self.name = name
        self.nested = []
        self.taken = {name, *_field_names(root)}
        self.owner = self.fresh("owner_")
        self.ref = self.fresh("reference")

    def fresh(self, prefix):
        name = prefix
        index = 0
        while name in self.taken:
            index += 1
            name = prefix + str(index)
        self.taken.add(name)
        return name

    def field_type(self, node):
        if node.kind in ("parameterBlock", "constantBuffer", "array"):
            if len(node.children) != 1:
                raise ValueError(f"{node.path}: expected a single element")
            element = self.field_type(node.children[0])
            if node.kind != "array":
                return element  # CB/PB are automatically dereferenced by ShaderStruct
            if not 0 < node.length < 2**64 - 1:
                raise ValueError(f"{node.path}: expected a fixed array length")
            return f"{_API}Array<{element}, {node.length}ULL>"
        if node.kind == "struct":
            name = self.fresh(f"Fields{len(self.nested)}")
            ctor, members = self.fields(name, node, root=False)
            body = indent("\n".join([ctor, *members]), "    ")
            self.nested.append(f"struct {name} final\n{{\n{body}\n}};")
            return name
        if node.kind in ("scalar", "vector", "matrix"):
            scalar = _SCALARS.get(node.scalar)
            if not scalar or not (1 <= node.rows <= 4 and 1 <= node.columns <= 4):
                raise ValueError(f"{node.path}: unsupported C++ value {node.scalar} {node.rows}x{node.columns}")
            return f'{_API}Value<{scalar}, "{node.scalar}", {node.rows}, {node.columns}>'
        if node.kind == "sampler":
            return _API + "Sampler"
        if node.kind == "resource":
            args = f"{_literal(node.access)}, {node.shape}ULL"
            if node.resource == "texture":
                return f"{_API}Texture<{args}>"
            if node.resource == "structuredBuffer":
                return f"{_API}StructuredBuffer<{args}>"
        raise ValueError(f"{node.path}: unsupported C++ field {node.kind} {node.resource}")

    def fields(self, name, node, root):
        used = {name}
        initializers, members = [], []
        if root:
            used.update(("Create", "DeclarationId"))
            initializers.append(f"{self.owner}({self.ref})")
        for ordinal, field in enumerate(node.children):
            member = _identifier(field.name, field.path, used)
            members.append(f"{self.field_type(field)} {member};")
            initializers.append(f'{member}({self.ref}.Field({ordinal}, "{member}"))')
        # Disallow memberwise rebinding, even on structs containing only numbers.
        members.extend([f"{name}({name} const&) = default;", f"{name}& operator=({name} const&) = delete;"])
        ctor = f"explicit {name}({_REF} const& {self.ref})"
        if initializers:
            ctor += "\n    : " + ",\n      ".join(initializers)
        return ctor + " {}", members

    def emit(self, module, block):
        name = self.name
        ctor, members = self.fields(name, block.root, root=True)
        private = [*self.nested, f"{_REF} {self.owner};", ctor]
        lines = [f"class {name} final", "{", indent("\n".join(private), "    "), "public:",
                 indent("\n".join(members), "    "),
                 f"    static constexpr char DeclarationId[] = {_literal(block.id)};",
                 f"    static {name} Create(::graphics_backend::CRenderBackend& device, ::std::string const& library)",
                 "    {",
                 "        static constexpr unsigned char declaration[] = {"]
        for i in range(0, len(block.logical), 16):
            lines.append("            " + ", ".join(f"0x{b:02x}" for b in block.logical[i:i+16]) + ",")
        lines.extend([
            "        };",
            f"        return {name}({_REF}(device.CreateDeclaredShaderStruct(",
            f"            (library + {_literal('::' + block.root.typeName)}).c_str(),",
            f"            {_literal(module.path)}, {_literal(block.root.path)}, declaration, sizeof(declaration))));",
            "    }",
            "    operator ::castl::shared_ptr<::graphics_backend::ShaderStruct>() const",
            "    {",
            f"        return {self.owner}.Validated();",
            "    }",
            "};",
        ])
        return "\n".join(lines)


def generate(namespace, modules):
    parts = namespace.split(".")
    if parts[0] == "std" or parts[0].startswith("_"):
        raise ValueError(f"reserved C++ namespace {namespace!r}")
    ns = "::".join(_identifier(part, namespace, set()) for part in parts)
    seen = set()
    lines = ["// <auto-generated />", "#pragma once", "#include <TypedShader.h>"]
    for module in sorted(modules, key=lambda m: m.name):
        mod = _identifier(module.name, module.path, seen)
        lines.extend(["", f"namespace {ns}::{mod}", "{"])
        classes = set()
        for block in sorted(module.blocks, key=lambda b: b.name):
            name = _identifier(block.name[:1].upper() + block.name[1:], block.root.path, classes)
            if name in ("Create", "DeclarationId"):
                raise ValueError(f"{block.root.path}: conflicting C++ class {name}")
            lines.append(indent(_Block(name, block.root).emit(module, block), "    "))
        lines.append("}")
    return "\n".join(lines) + "\n"
