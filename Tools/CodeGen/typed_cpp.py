"""C++20 field proxies for the shared logical shader declaration model."""
from textwrap import indent

from .writer_cpp import CppWriters, SCALARS, bytes_initializer, identifier, literal


_API = "::graphics_backend::typed_shader::"
_REF = _API + "Reference"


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
            scalar = SCALARS.get(node.scalar)
            if not scalar or not (1 <= node.rows <= 4 and 1 <= node.columns <= 4):
                raise ValueError(f"{node.path}: unsupported C++ value {node.scalar} {node.rows}x{node.columns}")
            return f'{_API}Value<{scalar}, "{node.scalar}", {node.rows}, {node.columns}>'
        if node.kind == "sampler":
            return _API + "Sampler"
        if node.kind == "resource":
            args = f"{literal(node.access)}, {node.shape}ULL"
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
            member = identifier(field.name, field.path, used)
            members.append(f"{self.field_type(field)} {member};")
            initializers.append(f'{member}({self.ref}.Field({ordinal}, "{member}"))')
        # Disallow memberwise rebinding, even on structs containing only numbers.
        members.extend([f"{name}({name} const&) = default;", f"{name}& operator=({name} const&) = delete;"])
        ctor = f"explicit {name}({_REF} const& {self.ref})"
        if initializers:
            ctor += "\n    : " + ",\n      ".join(initializers)
        return ctor + " {}", members

    def emit(self, module, block, writers):
        name = self.name
        public = {name, *(field.name for field in block.root.children)}
        factories = []
        for site in block.sites:
            if site.buffer:
                self.taken.add(identifier("Create" + site.name, site.node.path, public))
                factories.append(site)
        create_raw = self.fresh("CreateRaw")
        ctor, members = self.fields(name, block.root, root=True)
        private = [*self.nested, f"{_REF} {self.owner};", ctor]
        lines = [
            f"class {name} final", "{", indent("\n".join(private), "    "),
            f"    static ::castl::shared_ptr<::graphics_backend::ShaderStruct> {create_raw}(",
            "        ::graphics_backend::CRenderBackend& device, ::std::string const& library)",
            "    {",
            "        static constexpr unsigned char declaration[] = {",
            indent(bytes_initializer(block.logical), "            "),
            "        };",
            "        auto result = device.CreateDeclaredShaderStruct(",
            f"            (library + {literal('::' + block.root.typeName)}).c_str(),",
            f"            {literal(module.path)}, {literal(block.root.path)}, declaration, sizeof(declaration));",
            '        if (!result) throw ::std::invalid_argument("Missing declared shader block");',
            "        return result;",
            "    }",
            "public:",
            indent("\n".join(members), "    "),
            f"    static constexpr char DeclarationId[] = {literal(block.id)};",
            f"    static {name} Create(::graphics_backend::CRenderBackend& device, ::std::string const& library)",
            "    {",
            f"        return {name}({_REF}({create_raw}(device, library)));",
            "    }",
            *(indent(writers.factory(site, create_raw), "    ") for site in factories),
            "    operator ::castl::shared_ptr<::graphics_backend::ShaderStruct>() const",
            "    {",
            f"        return {self.owner}.Validated();",
            "    }",
            "};",
        ]
        return "\n".join(lines)


def generate(namespace, modules):
    parts = namespace.split(".")
    if parts[0] == "std" or parts[0].startswith("_"):
        raise ValueError(f"reserved C++ namespace {namespace!r}")
    ns = "::".join(identifier(part, namespace, set()) for part in parts)
    modules = sorted(modules, key=lambda m: m.name)
    seen = set()
    for module in modules:
        identifier(module.name, module.path, seen)
    writers = CppWriters(ns, modules, seen)
    lines = ["// <auto-generated />", "#pragma once", "#include <TypedShader.h>", writers.emit()]
    for module in modules:
        lines.extend(["", f"namespace {ns}::{module.name}", "{"])
        classes = set()
        for block in sorted(module.blocks, key=lambda b: b.name):
            name = identifier(block.name[:1].upper() + block.name[1:], block.root.path, classes)
            if name in ("Create", "DeclarationId"):
                raise ValueError(f"{block.root.path}: conflicting C++ class {name}")
            lines.append(indent(_Block(name, block.root).emit(module, block, writers), "    "))
        lines.append("}")
    return "\n".join(lines) + "\n"
