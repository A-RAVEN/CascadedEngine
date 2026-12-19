"""Emit ordinary CPU records and batch writers from validated per-use layouts."""
import re
from textwrap import indent

from .writer_model import WIDTH


SCALARS = {
    "bool": "bool", "float16": "::graphics_backend::typed_shader::HalfBits",
    "float32": "float", "float64": "double",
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


def identifier(name, path, used):
    if (not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name) or name in _KEYWORDS
            or "__" in name or re.match(r"_[A-Z]", name)):
        raise ValueError(f"{path}: invalid C++ identifier {name!r}")
    if name in used:
        raise ValueError(f"{path}: conflicting C++ identifier {name!r}")
    used.add(name)
    return name


def literal(text):
    # Keep UTF-8 bytes independent of the consumer's C++ execution character set.
    if "\0" in text:
        raise ValueError("NUL in shader declaration name")
    return '"' + "".join(chr(b) if 32 <= b < 127 and b not in (34, 92)
                         else f"\\{b:03o}" for b in text.encode("utf-8")) + '"'


def bytes_initializer(data):
    return "\n".join(", ".join(f"0x{b:02x}" for b in data[i:i+16]) + "," for i in range(0, len(data), 16))


def _align(size, alignment):
    return (size + alignment - 1) // alignment * alignment


def _cpu_layout(node):
    """Return size, alignment, and member offsets for naturally aligned C++ records.

    Verify the result against the consuming compiler before using the fast path.
    Keep array members aligned even after narrow fields such as bool.
    """
    if node.kind == "struct":
        size, alignment, offsets = 0, 1, []
        for child in node.children:
            width, align, _ = _cpu_layout(child)
            alignment = max(alignment, align)
            offsets.append(_align(size, align))
            size = offsets[-1] + width
        return _align(size, alignment), alignment, offsets
    if node.kind == "array":
        size, alignment, _ = _cpu_layout(node.children[0])
        return node.length * size, alignment, []
    width = 1 if node.scalar == "bool" else WIDTH[node.scalar]
    return width * node.rows * node.columns, width, []


def _store(node, target, source, dest, depth=0):
    raw = node.physical[target]
    if node.kind == "struct":
        for child in node.children:
            yield from _store(child, target, f"{source}.{child.name}", f"{dest} + {child.offset(target)}", depth)
        return
    if node.kind == "array":
        child, = node.children
        i = f"i{depth}"
        yield f"for (::std::size_t {i} = 0; {i} < {node.length}; ++{i})"
        yield "{"
        body = _store(child, target, f"{source}[{i}]", f"{dest} + {i} * {raw['elementStride']}", depth + 1)
        yield indent("\n".join(body), "    ")
        yield "}"
        return

    width = WIDTH[node.scalar]
    if node.kind == "scalar":
        if node.scalar == "bool":
            yield f"StoreBool({dest}, {source});"
        else:
            yield f"::std::memcpy({dest}, &{source}, {width});"
        return
    matrix = node.kind == "matrix"
    column = matrix and raw["major"] == "column"
    # The Mesh3D transform convention requires exactly one mathematical
    # transpose. A column-major destination cancels the memory permutation.
    transform = matrix and node.scalar == "float32" and node.rows == node.columns == 4
    vectors, lanes = (node.columns, node.rows) if column else (node.rows, node.columns)
    step = raw["matrixStride"] if matrix else 0
    for i in range(vectors):
        dst = f"{dest} + {i * step}"
        if column == transform and node.scalar != "bool":
            yield f"::std::memcpy({dst}, {source}.data() + {i * lanes}, {lanes * width});"
            continue
        for j in range(lanes):
            index = j * node.columns + i if column != transform else i * node.columns + j
            if node.scalar == "bool":
                yield f"StoreBool({dst} + {j * width}, {source}[{index}]);"
            else:
                yield f"::std::memcpy({dst} + {j * width}, &{source}[{index}], {width});"


class CppWriters:
    def __init__(self, ns, modules, used):
        self.ns = ns
        self.used = used
        self.name = "ShaderWriters_" + modules[0].name
        self.records = {}
        self.writers = {}
        self.contracts = {}
        self.scalars = set()
        for module in modules:
            for block in module.blocks:
                for site in block.sites:
                    self._declare(site.node)
                    for writer in site.writers.values():
                        self.writers[writer.name] = writer
                        if site.buffer:
                            self.contracts.setdefault(writer.contract, f"Layout{len(self.contracts)}")
        if self.writers:
            identifier(self.name, ns, used)

    def _type(self, node):
        if node.kind == "struct":
            return f"::{self.ns}::{node.typeName}"
        if node.kind == "array":
            return f"::std::array<{self._type(node.children[0])}, {node.length}>"
        scalar = SCALARS[node.scalar]
        return scalar if node.kind == "scalar" else f"::std::array<{scalar}, {node.rows * node.columns}>"

    def _record_type(self, node):
        if node.kind == "array":
            return f"::graphics_backend::ShaderArray<{self._record_type(node.children[0])}, {node.length}>"
        if node.kind == "vector":
            return f"::graphics_backend::ShaderVector<{SCALARS[node.scalar]}, {node.columns}>"
        if node.kind == "matrix":
            return f"::graphics_backend::ShaderMatrix<{SCALARS[node.scalar]}, {node.rows}, {node.columns}>"
        return self._type(node)

    def _declare(self, node):
        if node.kind == "struct" and node.typeName in self.records:
            return
        for child in node.children:
            self._declare(child)
        if node.kind == "array":
            return
        if node.kind != "struct":
            self.scalars.add(node.scalar)
            return
        name = identifier(node.typeName, node.path, self.used)
        reserved = {"Create", "ShaderRecord"}
        identifier(name, node.path, reserved)
        lines = [f"struct {name} final", "{", "    using ShaderRecord = void;"]
        args, values, checks = [], [], []
        size, alignment, offsets = _cpu_layout(node)
        for index, child in enumerate(node.children):
            member = identifier(child.name, child.path, reserved)
            typ = self._type(child)
            lines.append(f"    {typ} {member};")
            args.append(f"{typ} value{index}")
            values.append(f"value{index}")
            checks.append(f"static_assert(offsetof({name}, {member}) == {offsets[index]});")
        lines.extend([
            f"    static constexpr {name} Create({', '.join(args)})",
            "    {",
            f"        return {{{', '.join(values)}}};",
            "    }",
            "};",
            f"static_assert(::std::is_trivially_copyable_v<{name}> && ::std::is_standard_layout_v<{name}>);",
            f"static_assert(sizeof({name}) == {size} && alignof({name}) == {alignment});",
            *checks,
        ])
        self.records[name] = "\n".join(lines)

    def _writer(self, w):
        typ = self._record_type(w.node)
        size, _, _ = _cpu_layout(w.node)
        lines = [f"inline void {w.name}(::std::span<{typ} const> records, ::std::span<unsigned char> destination)",
                 "{",
                 f"    constexpr ::std::size_t stride = {w.stride};",
                 "    if (records.size() > (::std::numeric_limits<::std::size_t>::max)() / stride ||",
                 "        destination.size() != records.size() * stride)",
                 '        throw ::std::length_error("Shader writer destination size mismatch");',
                 "    if (records.empty()) return;"]
        if w.direct and size == w.stride:
            lines.extend([f"    static_assert(sizeof({typ}) == stride);",
                          "    ::std::memcpy(destination.data(), records.data(), destination.size());"])
        else:
            lines.extend(["    ::std::memset(destination.data(), 0, destination.size());",
                          "    auto* dest = destination.data();",
                          "    for (auto const& record : records)",
                          "    {",
                          indent("\n".join(_store(w.node, w.target, "record", "dest")), "        "),
                          "        dest += stride;",
                          "    }"])
        return "\n".join([*lines, "}"])

    def emit(self):
        if not self.writers:
            return ""
        lines = ["#include <limits>", "#include <span>", f"namespace {self.ns}", "{",
                 "    static_assert(::std::endian::native == ::std::endian::little);"]
        for scalar in sorted(self.scalars):
            width = 1 if scalar == "bool" else WIDTH[scalar]
            lines.append(f"    static_assert(sizeof({SCALARS[scalar]}) == {width});")
            if scalar in ("float32", "float64"):
                lines.append(f"    static_assert(::std::numeric_limits<{SCALARS[scalar]}>::is_iec559);")
        if self.records:
            lines.extend(["#pragma pack(push, 8)", indent("\n\n".join(self.records.values()), "    "),
                          "#pragma pack(pop)"])
        lines.extend([f"    namespace {self.name}", "    {"])
        for contract, name in self.contracts.items():
            lines.extend([f"        inline constexpr unsigned char {name}[] = {{",
                          indent(bytes_initializer(contract), "            "), "        };"])
        if "bool" in self.scalars:
            lines.extend(["        inline void StoreBool(unsigned char* dest, bool value)",
                          "        {",
                          f"            ::std::uint{WIDTH['bool'] * 8}_t word = value ? 1u : 0u;",
                          "            ::std::memcpy(dest, &word, sizeof(word));",
                          "        }"])
        for w in self.writers.values():
            lines.append(indent(self._writer(w), "        "))
        return "\n".join([*lines, "    }", "}"])

    def factory(self, site, create_raw):
        buffer = f"::graphics_backend::ShaderBuffer<{self._record_type(site.node)}>"
        key = literal(site.key)
        lines = [f"static {buffer} Create{site.name}(",
                 "    ::graphics_backend::CRenderBackend& device, ::std::string const& library, ::std::uint64_t count)",
                 "{",
                 f"    auto block = {create_raw}(device, library);"]
        for contract, name in dict.fromkeys((w.contract, w.name) for w in site.writers.values()):
            layout = f"::{self.ns}::{self.name}::{self.contracts[contract]}"
            writer = f"::{self.ns}::{self.name}::{name}"
            lines.extend([f"    if (block->MatchesBufferLayout({key}, {layout}, sizeof({layout})))",
                          f"        return {buffer}::Create(device, block, {key}, count, {writer});"])
        message = f"Unknown shader buffer layout for {site.key}. Regenerate shader parameters."
        return "\n".join([*lines, f"    throw ::std::runtime_error({literal(message)});", "}"])
