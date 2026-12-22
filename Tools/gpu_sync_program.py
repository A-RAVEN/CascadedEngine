"""GS-04 version 1 integer buffer programs and their CPU reference."""

import copy
import json

MASK = (1 << 32) - 1
DIRECT = 1
COMPUTE = 2
GENERATOR = "xorshift32-v1"

_BASE = {"id", "op", "r", "gen"}
_FIELDS = {
    "new": _BASE,
    "free": _BASE,
    "read": _BASE,
    "put": _BASE | {"g", "offset", "values"},
    "add": _BASE | {"g", "src", "sg", "q", "add"},
}


class _XorShift32:
    def __init__(self, seed):
        self.state = seed

    def next(self):
        value = self.state
        value ^= (value << 13) & MASK
        value ^= value >> 17
        value ^= (value << 5) & MASK
        self.state = value
        return value


def _integer(value, minimum, maximum, label):
    if type(value) is not int or not minimum <= value <= maximum:
        raise ValueError(f"{label} must be an integer in [{minimum}, {maximum}]")
    return value


def _envelope(seed, words, ops):
    return dict(version=1, kind="words", generator=GENERATOR, seed=seed,
                words=words, gate=[], ops=ops)


def generate(seed):
    """Generate a bounded program with two readers of the pre-overwrite data."""
    _integer(seed, 1, MASK, "seed")
    rng = _XorShift32(seed)
    words = 4 + rng.next() % 13
    ops = []
    graph = 0

    def emit(op, r, gen=1, **fields):
        ops.append(dict(id=len(ops) + 1, op=op, r=r, gen=gen, **fields))

    def put(r, values, offset=0, gen=1, same_graph=False):
        nonlocal graph
        graph += not same_graph
        emit("put", r, gen, g=graph, offset=offset, values=values)

    def add(r, src, q, *, same_graph=False):
        nonlocal graph
        graph += not same_graph
        emit("add", r, g=graph, src=src, sg=1, q=q, add=rng.next())

    def data():
        return [rng.next() for _ in range(words)]

    for slot in range(1, 9):
        emit("new", slot)

    # This entire graph and its slot lifetime can be removed.
    put(8, data())
    put(1, data())
    put(2, data(), same_graph=bool(rng.next() & 1))
    readers = [(3, DIRECT), (4, COMPUTE)]
    if rng.next() & 1:
        readers.reverse()
    for slot, q in readers:
        add(slot, 1, q)

    add(1, 2, DIRECT)
    offset = 1 + rng.next() % (words - 2)
    count = 1 + rng.next() % (words - 1 - offset)
    put(1, [rng.next() for _ in range(count)], offset=offset)
    add(5, 1, DIRECT)
    add(6, 4, DIRECT, same_graph=bool(rng.next() & 1))
    emit("free", 1)
    emit("new", 1, 2)
    put(1, data(), gen=2, same_graph=False)

    # An additional independent Direct operation varies use of the redundant slot.
    if rng.next() & 1:
        add(7, 2, DIRECT)

    for read_id, (slot, gen) in enumerate([(3, 1), (6, 1), (5, 1), (1, 2)], 90):
        ops.append(dict(id=read_id, op="read", r=slot, gen=gen))
    return _envelope(seed, words, ops)


def validate(program):
    """Validate the closed input format and interpret all terminal reads."""
    fields = {"version", "kind", "generator", "seed", "words", "gate", "ops"}
    if type(program) is not dict or program.keys() != fields:
        raise ValueError("invalid words program fields")
    _integer(program["version"], 1, 1, "version")
    if program["kind"] != "words" or program["generator"] != GENERATOR:
        raise ValueError("unsupported words program format")
    if program["gate"] != []:
        raise ValueError("version 1 words program requires an empty gate")
    _integer(program["seed"], 1, MASK, "seed")
    words = _integer(program["words"], 4, 16, "words")
    ops = program["ops"]
    if type(ops) is not list or not 1 <= len(ops) <= 96:
        raise ValueError("program requires 1 to 96 operations")

    ids = set()
    active = {}
    generations = {}
    last_queue = {}
    creates = 0
    graph = 0
    graph_open = False
    graph_kind = None
    participants = set()
    expected = {}

    def buffer(slot, generation):
        if slot not in active or generations[slot] != generation:
            raise ValueError(f"slot {slot} generation {generation} is not live")
        return active[slot]

    for op in ops:
        if type(op) is not dict or type(op.get("op")) is not str:
            raise ValueError("invalid operation")
        kind = op["op"]
        if kind not in _FIELDS or op.keys() != _FIELDS[kind]:
            raise ValueError(f"invalid fields for operation {kind}")
        ident = _integer(op["id"], 1, MASK, "id")
        if ident in ids:
            raise ValueError(f"repeated operation id {ident}")
        ids.add(ident)
        slot = _integer(op["r"], 1, 64, "r")
        generation = _integer(op["gen"], 1, MASK, "gen")
        if expected and kind != "read":
            raise ValueError("readback operations must be terminal")

        if kind in {"new", "free", "read"}:
            graph_open = False
        if kind == "new":
            creates += 1
            if creates > 64 or creates * words * 4 > 16 * 1024 * 1024:
                raise ValueError("resource allocation budget exceeded")
            if slot in active or generation != generations.get(slot, 0) + 1:
                raise ValueError(f"invalid creation of slot {slot} generation {generation}")
            generations[slot] = generation
            active[slot] = [None] * words
            last_queue.pop(slot, None)
            continue
        data = buffer(slot, generation)
        if kind == "free":
            del active[slot]
            continue
        if kind == "read":
            if last_queue.get(slot) != DIRECT or None in data:
                raise ValueError("read requires defined data whose last access was Direct")
            expected[str(ident)] = data.copy()
            continue

        group = _integer(op["g"], 1, MASK, "g")
        queue = DIRECT if kind == "put" else _integer(op["q"], DIRECT, COMPUTE, "q")
        objects = {slot}
        if kind == "add":
            source = _integer(op["src"], 1, 64, "src")
            source_gen = _integer(op["sg"], 1, MASK, "sg")
            if source == slot:
                raise ValueError("add source and destination must differ")
            source_data = buffer(source, source_gen)
            objects.add(source)

        if group > graph:
            graph = group
            graph_open = True
            graph_kind = (kind, queue)
            participants.clear()
        if (group != graph or not graph_open or graph_kind != (kind, queue)
                or participants.intersection(objects)):
            raise ValueError(f"invalid command grouping at graph {group}")
        participants.update(objects)

        if kind == "put":
            offset = _integer(op["offset"], 0, words - 1, "offset")
            values = op["values"]
            if type(values) is not list or not 1 <= len(values) <= words - offset:
                raise ValueError("put range is empty or out of bounds")
            data[offset:offset + len(values)] = [
                _integer(value, 0, MASK, "word") for value in values
            ]
        else:
            increment = _integer(op["add"], 0, MASK, "add")
            if None in source_data:
                raise ValueError("add reads undefined words")
            data[:] = [(word + increment) & MASK for word in source_data]
        for participant in objects:
            last_queue[participant] = queue

    if not expected:
        raise ValueError("program requires terminal reads")
    if len(json.dumps(program, separators=(",", ":"))) > 256 * 1024:
        raise ValueError("program exceeds input size limit")
    return expected


def encode(program):
    """Emit the validated native fixture wire format."""
    validate(program)
    ops = program["ops"]
    lines = [f"GS4 1 {program['words']} {len(ops)}"]
    for op in ops:
        kind = op["op"]
        row = [op["id"], kind, op["r"], op["gen"]]
        if kind == "put":
            row.extend([op["g"], op["offset"], len(op["values"]), *op["values"]])
        elif kind == "add":
            row.extend(op[key] for key in ("g", "src", "sg", "q", "add"))
        lines.append(" ".join(map(str, row)))
    return "\n".join(lines) + "\n"


def candidates(program):
    """Yield ordered simplifications; consumers validate and check coverage."""
    ops = program["ops"]

    def omit(predicate):
        return copy.deepcopy({**program, "ops": [op for op in ops if not predicate(op)]})

    graphs = dict.fromkeys(op["g"] for op in ops if "g" in op)
    for graph in graphs:
        yield f"delete graph {graph}", omit(lambda op: op.get("g") == graph)

    def mentions(op, slot, gen):
        return ((op["r"], op["gen"]) == (slot, gen)
                or (op.get("src"), op.get("sg")) == (slot, gen))

    for op in ops:
        if op["op"] == "new":
            slot, gen = op["r"], op["gen"]
            yield f"delete slot {slot} generation {gen}", omit(
                lambda step: mentions(step, slot, gen)
            )
    for op in ops:
        ident = op["id"]
        yield f"delete operation {ident}", omit(lambda step: step["id"] == ident)
    if program["words"] > 4:
        candidate = copy.deepcopy(program)
        candidate["words"] -= 1
        for op in candidate["ops"]:
            if op["op"] == "put":
                count = max(0, candidate["words"] - op["offset"])
                del op["values"][count:]
        yield "drop final word from every slot", candidate

    for index, op in enumerate(ops):
        ident = op["id"]
        if op["op"] == "put":
            if len(op["values"]) > 1:
                candidate = copy.deepcopy(program)
                candidate["ops"][index]["values"].pop()
                yield f"shorten upload {ident}", candidate
            if any(op["values"]):
                candidate = copy.deepcopy(program)
                candidate["ops"][index]["values"] = [0] * len(op["values"])
                yield f"zero upload {ident}", candidate
        elif op["op"] == "add" and op["add"]:
            candidate = copy.deepcopy(program)
            candidate["ops"][index]["add"] = 0
            yield f"zero increment {ident}", candidate


def calibrate():
    """Check hand-computed results and validate explicit rejection controls."""
    raw = [
        ("new", 1, 1, {}),
        ("new", 2, 1, {}),
        ("put", 1, 1, dict(g=1, offset=0, values=[MASK, 10, 20, 30])),
        ("add", 2, 1, dict(g=2, src=1, sg=1, q=DIRECT, add=1)),
        ("put", 2, 1, dict(g=3, offset=1, values=[42])),
        ("free", 1, 1, {}),
        ("new", 1, 2, {}),
        ("put", 1, 2, dict(g=4, offset=0, values=[7, 8, 9, 10])),
        ("read", 2, 1, {}),
        ("read", 1, 2, {}),
    ]
    ops = [dict(id=90 if i == 9 else 91 if i == 10 else i, op=kind, r=slot,
                gen=gen, **fields)
           for i, (kind, slot, gen, fields) in enumerate(raw, 1)]
    original = _envelope(17, 4, ops)
    expected = {"90": [0, 42, 21, 31], "91": [7, 8, 9, 10]}
    actual = validate(original)
    mutations = {
        "bounds": (4, "offset", 4),
        "dangling": (3, "sg", 2),
        "undefined": (2, "values", [MASK]),
        "self_conflict": (3, "src", 2),
        "mixed_graph": (3, "g", 1),
        "compute_last": (3, "q", COMPUTE),
        "new_generation_undefined": (7, "values", [7, 8, 9]),
    }
    controls = {}
    for label, (index, field, value) in mutations.items():
        control = copy.deepcopy(original)
        control["ops"][index][field] = value
        if label == "compute_last":
            del control["ops"][4]
        try:
            validate(control)
        except ValueError as exc:
            controls[label] = str(exc)
        else:
            controls[label] = None
    return dict(ok=actual == expected and all(controls.values()), expected=expected,
                actual=actual, rejected=controls)
