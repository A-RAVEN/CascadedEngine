"""Per-use CPU records and physical writer contracts shared by both emitters."""
from dataclasses import dataclass
from struct import pack

from .shader_parameters import require
from .typed_model import MISSING, Node

WIDTH = {"bool": 4, **{f"{t}{b}": b // 8 for t in ("float", "uint", "int")
                      for b in (8, 16, 32, 64) if t != "float" or b != 8}}


@dataclass
class Writer:
    name: str
    node: Node
    target: str
    size: int
    stride: int
    direct: bool
    contract: bytes


@dataclass
class Site:
    name: str
    node: Node
    buffer: bool
    key: str
    writers: dict


def walk(node):
    yield node
    for child in node.children:
        yield from walk(child)


def semantic(node):
    return (node.kind, node.typeName, node.scalar, node.rows, node.columns, node.length,
            node.access, node.resource, node.shape, tuple((c.name, semantic(c)) for c in node.children))


def physical(node, target, stride):
    """Match ShaderLayoutContract::Describe(physical) exactly, including nested member origins."""
    out = bytearray(pack("<Q", stride))

    def number(value):
        require(value is None or type(value) is int and 0 <= value < MISSING, node.path, "invalid layout number")
        out.extend(pack("<Q", MISSING if value is None else value))

    def text(value):
        raw = value.encode()
        number(len(raw))
        out.extend(raw)

    for n in walk(node):
        raw = n.physical[target]
        for k in ("size", "alignment", "stride", "elementStride", "matrixStride"):
            number(raw[k])
        text(raw["major"])
        offsets = [] if n is node else [o for o in raw["offsets"] if o["category"] == "byte"]
        number(len(offsets))
        for o in offsets:
            text(o["category"])
            for k in ("index", "space", "count", "stride"):
                number(o[k])
    for n in walk(node):
        if n.kind == "struct":
            text(n.typeName)
    return bytes(out)


def validate(node, target):
    """Validate every effective byte range, returning compatibility with the packed CPU record."""
    raw = node.physical[target]
    size = raw["size"]
    path = target + ":" + node.path
    alignment = raw["alignment"]
    require(type(alignment) is int and 0 < alignment < MISSING, path, "invalid alignment")
    require(type(size) is int and 0 < size <= 0x7fffffff, path, "invalid record size")
    require(type(raw["stride"]) is int and size <= raw["stride"] <= 0x7fffffff, path, "invalid type stride")
    if node.kind == "struct":
        require(node.children, path, "empty struct")
        end, direct = 0, True
        for c in node.children:
            offsets = [o["index"] for o in c.physical[target]["offsets"] if o["category"] == "byte"]
            require(len(offsets) == 1 and type(offsets[0]) is int, c.path, "missing byte offset")
            start = offsets[0]
            valid = validate(c, target)
            require(start >= end, c.path, "overlapping record field")
            direct &= valid and start == end
            end = start + c.physical[target]["size"]
            require(end <= size, c.path, "field outside record")
        return direct and end == size
    if node.kind == "array":
        child, = node.children
        require(child.offset(target) == 0, path, "invalid array element offset")
        packed = validate(child, target)
        step, width = raw["elementStride"], child.physical[target]["size"]
        require(type(step) is int and step >= width and (node.length - 1) * step + width <= size
                and size <= node.length * step, path, "invalid array stride")
        return packed and step == width and size == width * node.length
    require(node.kind in ("scalar", "vector", "matrix") and node.scalar in WIDTH
            and 1 <= node.rows <= 4 and 1 <= node.columns <= 4, path, "unrepresentable CPU value")
    width = WIDTH[node.scalar]
    direct = node.scalar != "bool"
    if node.kind == "matrix":
        step = raw["matrixStride"]
        require(raw["major"] in ("row", "column") and type(step) is int, path, "missing matrix major/stride")
        rows, cols = node.rows, node.columns
        if raw["major"] == "column":
            rows, cols = cols, rows
        pitch = (cols * width + alignment - 1) // alignment * alignment
        require(step == pitch and raw["stride"] == rows * pitch and
                size in (rows * step, (rows - 1) * step + cols * width),
                path, "invalid matrix stride")
        transpose = node.scalar == "float32" and node.rows == node.columns == 4
        direct &= (raw["major"] == "column") == transpose and step == cols * width
    else:
        require(node.rows == 1 and (node.kind != "scalar" or node.columns == 1)
                and size == node.columns * width, path, "invalid scalar/vector width")
    return direct and size == node.rows * node.columns * width


def data_only(node):
    return all(n.kind in ("scalar", "matrix", "vector", "array", "struct") for n in walk(node))


def sites(node, name="", key=""):
    if node.resource == "structuredBuffer":
        yield name, node.children[0], node, key
    elif node.kind in ("constantBuffer", "parameterBlock"):
        inner = node.children[0]
        if data_only(inner):
            yield name, inner, None, key
        else:
            yield from sites(inner, name, key)
    elif node.kind == "array":
        yield from sites(node.children[0], name, key + "/0")
    elif node.kind == "struct":
        if not key and data_only(node):
            yield "Value", node, None, key
        for ordinal, child in enumerate(node.children):
            label = child.name[0].upper() + child.name[1:]
            yield from sites(child, name + label, (key + "/" if key else "#") + f"{ordinal}:{child.name}")


def prepare(modules):
    writers, blocks, records = {}, {}, {}
    for module in modules:
        for block in module.blocks:
            root = block.root
            identity = semantic(root)
            expected, source = blocks.setdefault(root.typeName, (identity, module.path))
            require(expected == identity, module.path, f"conflicting layout for {root.typeName} in {source}")
            for target, rows in block.targets.items():
                for n, raw in zip(walk(root), rows, strict=True):
                    require(raw["typeName"] == n.typeName, n.path, "inconsistent logical type name")
                    n.physical[target] = raw
            names = set()
            for name, element, buffer, key in sites(root):
                require(name not in names, root.path, f"conflicting writer name {name}")
                names.add(name)
                require(data_only(element), element.path, "record contains a resource")
                for n in walk(element):
                    if n.kind == "struct":
                        sig, source = records.setdefault(n.typeName, (semantic(n), module.path))
                        require(sig == semantic(n), module.path, f"conflicting record {n.typeName} in {source}")
                site = Site(name, element, buffer is not None, key, {})
                for target in ("spirv", "dxil"):
                    packed = validate(element, target)
                    size = element.physical[target]["size"]
                    step = buffer.physical[target]["elementStride"] if buffer else size
                    require(type(step) is int and size <= step <= 0x7fffffff, element.path, "invalid buffer stride")
                    contract = physical(element, target, step)
                    # Natural alignment can differ without changing a single
                    # write. Validate both full contracts but share the body.
                    operations = tuple((n.offset(target) if n is not element else 0,
                                        *(n.physical[target][k] for k in ("size", "elementStride", "matrixStride", "major")))
                                       for n in walk(element))
                    identity = (semantic(element), operations, step)
                    label = writers.setdefault(identity, "Write" + str(len(writers)))
                    site.writers[target] = Writer(label, element, target, size, step,
                                                   packed and size == step, contract)
                block.sites.append(site)
    return modules
