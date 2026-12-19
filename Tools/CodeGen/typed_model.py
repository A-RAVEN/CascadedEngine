"""Normalize S6 targetLayout trees once for both shader-object emitters."""
from dataclasses import dataclass, field
import hashlib
import struct

from .shader_parameters import identifier, require, logical_layout_key

MISSING = 2**64 - 1


@dataclass
class Node:
    path: str
    name: str
    kind: str
    typeName: str
    scalar: str
    resource: str
    access: str
    shape: int
    rows: int
    columns: int
    length: int
    children: list
    physical: dict = field(default_factory=dict)

    def offset(self, target):
        return next((o["index"] or 0 for o in self.physical[target]["offsets"] if o["category"] == "byte"), 0)


@dataclass
class Block:
    name: str
    root: Node
    logical: bytes
    id: str
    # The two use-site trees keep their independent physical representations.
    targets: dict
    sites: list = field(default_factory=list)


@dataclass
class Module:
    name: str
    path: str
    blocks: list[Block]


def _number(value, path):
    if value is None:
        return MISSING
    require(type(value) is int and 0 <= value < MISSING, path, "invalid reflection coordinate")
    return value


def _roots(doc, target, module):
    layout = doc.get("targetLayout")
    require(doc.get("version") == 1 and doc.get("module") == module and doc.get("target") == target and
            isinstance(layout, dict) and layout.get("version") == 1 and layout.get("target") == target,
            module, f"missing or stale {target} targetLayout")
    projected = doc.get("layout", {}).get("parameters", [])
    for p in projected:
        t = p["type"]
        if t["kind"] == "parameterBlock":
            require(type(t.get("layoutKey")) is int and t["layoutKey"] == logical_layout_key(t["element"]),
                    p["name"], "layoutKey disagrees with reflected fields")
    nodes = layout.get("nodes")
    require(isinstance(nodes, list) and nodes, module, "empty layout")
    roots, stack, seen = {}, [], set()
    for i, n in enumerate(nodes):
        require(isinstance(n, dict), module, "malformed node")
        path = n.get("path")
        require(isinstance(path, str) and path and path not in seen, module, "duplicate or invalid path")
        seen.add(path)
        parent = _number(n.get("parent"), path)
        while stack and stack[-1] != parent:
            stack.pop()
        if parent == MISSING:
            if not path.startswith("entries."):
                require(n.get("kind") in ("parameterBlock", "constantBuffer") and path == n.get("name"),
                        path, "expected an explicit block")
                roots[identifier(path, module)] = i
        else:
            require(stack and parent < i, path, "layout is not in declaration order")
            p = nodes[parent]
            suffix = {"array": "[]", "resource": "[record]", "constantBuffer": "->", "parameterBlock": "->"}
            if p["kind"] == "struct":
                expected = "." + identifier(n.get("name"), path)
            else:
                require(p["kind"] in suffix and n.get("name") == "", path, "invalid element")
                expected = suffix[p["kind"]]
            require(path == p["path"] + expected, path, "inconsistent use path")
        stack.append(i)
    require(roots, module, "no explicit shader blocks")
    result = {name: _block(nodes, i) for name, i in roots.items()}
    require({p["name"] for p in projected} == roots.keys(), module, "inconsistent block names")
    for p in projected:
        root, _, raw, kind = result[p["name"]]
        require(kind == p["type"]["kind"], root.path, "inconsistent root container")
        _crosscheck(p["type"]["element"], root, iter(raw))
    return result


def _crosscheck(projected, node, rows, offset=None):
    """Reject contradictions between the two independently exported projections."""
    raw = next(rows)
    if offset is not None:
        byte = [o["index"] for o in raw["offsets"] if o["category"] == "byte"]
        require(byte == [offset], node.path, "inconsistent field offset or overlapping record")
    for key in ("kind", "size", "alignment", "stride", "major", "scalar", "length", "elementStride",
                "rows", "columns", "resource", "access"):
        if key in projected:
            require(projected[key] == raw[key], node.path, f"inconsistent {key}")
    if node.kind == "struct":
        require(projected["name"] == node.typeName, node.path, "inconsistent struct name")
        fields = projected["fields"]
        require(len(fields) == len(node.children), node.path, "inconsistent field count")
        for field, child in zip(fields, node.children):
            require(field["name"] == child.name, child.path, "inconsistent member")
            _crosscheck(field["type"], child, rows, field.get("offset"))
    elif "element" in projected:
        require(len(node.children) == 1, node.path, "missing element")
        _crosscheck(projected["element"], node.children[0], rows)


def _block(nodes, container):
    start = container + 1
    require(start < len(nodes) and nodes[start].get("parent") == container and nodes[start].get("kind") == "struct",
            nodes[container]["path"], "expected a struct block")
    tree, wire = [], bytearray()
    for raw in nodes[container:]:
        path = raw["path"]
        if len(tree) > 1 and (raw["parent"] is None or raw["parent"] < start):
            require(raw["parent"] != container, path, "duplicate block element")
            break
        strings = [raw.get(k) for k in ("path", "name", "kind", "typeName", "scalar", "resource", "access")]
        require(all(isinstance(s, str) for s in strings), path, "incomplete declaration")
        coords = [_number(raw[k], path) for k in ("shape", "rows", "columns", "length")]
        node = Node(*strings, *coords, [])
        if node.kind == "array":
            require(0 < node.length <= 0x7fffffff, path, "invalid fixed array length")
        if node.kind == "resource":
            require(node.resource in ("structuredBuffer", "texture"), path, "unsupported binding class")
        parent = raw["parent"] - container if tree else MISSING
        if tree:
            tree[parent].children.append(node)
        tree.append(node)
        # ShaderLayoutContract::Describe, logical stream. Equality is byte
        # equality. The declaration id below is only a reproducible label.
        wire.extend(struct.pack("<Q", parent))
        for text in (node.name if parent != MISSING else "", node.kind, node.scalar, node.resource, node.access):
            utf8 = text.encode("utf8")
            wire.extend(struct.pack("<Q", len(utf8)))
            wire.extend(utf8)
        wire.extend(struct.pack("<4Q", *coords))
    for n in tree:
        if n.kind in ("constantBuffer", "parameterBlock", "array") or n.resource == "structuredBuffer":
            require(len(n.children) == 1, n.path, "expected one element")
    return tree[1], bytes(wire), nodes[start:start + len(tree) - 1], nodes[container]["kind"]


def build(modules):
    result = []
    names = set()
    for name, spirv, dxil in modules:
        path = spirv["module"]
        require(name not in names, path, "duplicate class")
        names.add(identifier(name, path))
        a, b = (_roots(doc, target, path) for doc, target in ((spirv, "spirv"), (dxil, "dxil")))
        require(a.keys() == b.keys(), path, "block names differ across targets")
        blocks = []
        for key in sorted(a):
            root, logical, vk, kind = a[key]
            other, second, dx, dx_kind = b[key]
            require(logical == second and kind == dx_kind and root.typeName == other.typeName,
                    f"{path}:{key}", "logical declaration mismatch across targets")
            identity = "\0".join((path, kind, root.path, root.typeName, "")).encode("utf8") + logical
            blocks.append(Block(key, root, logical, hashlib.sha256(identity).hexdigest(), {"spirv": vk, "dxil": dx}))
        result.append(Module(name, path, blocks))
    require(result, "manifest", "no modules")
    from .writer_model import prepare
    return prepare(sorted(result, key=lambda m: m.name))
