"""Version 1 generated input and word reference for the directed alias fixture."""

import check_gpu_alias_handoffs as handoffs

MASK = (1 << 32) - 1


def uint32(value):
    if type(value) is not int or not 0 <= value <= MASK:
        raise ValueError("alias input is not a uint32")
    return value


def template(seed, shape, words):
    seed = uint32(seed)
    if not seed or shape not in handoffs.SHAPES:
        raise ValueError("invalid alias seed or shape")
    generations = []
    pass_id = 1
    for index, (units, depth, queue) in enumerate(handoffs.SHAPES[shape]):
        name = chr(ord("A") + index)
        initial = dict(base=words(), first=words(), last=words())
        passes = []
        for level in range(depth + 2):
            passes.append(dict(id=pass_id, src=f"{name}:{level}", dst=f"{name}:{level+1}", increment=words()))
            pass_id += 1
        final = f"{name}:{depth+2}"
        witnesses = [dict(id=f"{name}:witness", source=final, target=final)]
        if queue == 2:
            witnesses.append(dict(id=f"{name}:return-direct", source=final, target=f"{name}:{depth+3}", increment=0))
        generations.append(dict(name=name, units=units, depth=depth, queue="compute" if queue == 2 else "direct",
                                initial=initial, passes=passes, witnesses=witnesses))
    return dict(version=1, kind="alias", generator="xorshift32-v1", seed=seed, shape=shape, gate=[],
                layout="directed", generations=generations)


def generate(seed, shape):
    state = seed

    def next_word():
        nonlocal state
        state = (state ^ (state << 13)) & MASK
        state ^= state >> 17
        state = (state ^ (state << 5)) & MASK
        return state

    return template(seed, shape, next_word)


def validate(program):
    """Interpret a saved manifest without regenerating its numeric operands."""
    def parameters():
        for generation in program["generations"]:
            for key in ("base", "first", "last"):
                yield uint32(generation["initial"][key])
            for dispatch in generation["passes"]:
                yield uint32(dispatch["increment"])

    try:
        inputs = parameters()
        expected_template = template(program["seed"], program["shape"], lambda: next(inputs))
        if (program != expected_template or type(program["version"]) is not int or
                any(type(g[field]) is not int for g in program["generations"] for field in ("units", "depth")) or
                any(type(p["id"]) is not int for g in program["generations"] for p in g["passes"]) or
                any(type(w["increment"]) is not int for g in program["generations"] for w in g["witnesses"]
                    if "increment" in w)):
            raise ValueError("alias manifest changes directed topology or input chain")
    except (KeyError, TypeError, StopIteration) as exc:
        raise ValueError("malformed alias manifest") from exc

    reference = {}
    for generation in program["generations"]:
        initial = generation["initial"]
        count = generation["units"] * handoffs.UNIT // 4
        values = [(initial["base"] + index) & MASK for index in range(count)]
        values[0], values[-1] = initial["first"], initial["last"]
        for dispatch in generation["passes"]:
            values = [(value + dispatch["increment"]) & MASK for value in values]
        for witness in generation["witnesses"]:
            reference[witness["id"]] = [(value + witness.get("increment", 0)) & MASK for value in values]
    return reference


def encode(program):
    validate(program)
    generations = program["generations"]
    lines = [f"GS04-alias-v1 {program['shape']} {len(generations)}"]
    for generation in generations:
        initial = generation["initial"]
        lines.append(f"{generation['name']} {generation['units']} {generation['depth']} {generation['queue']}"
                     f" {initial['base']} {initial['first']} {initial['last']}")
        lines.extend(f"{p['id']} {p['src']} {p['dst']} {p['increment']}" for p in generation["passes"])
        for witness in generation["witnesses"]:
            line = f"{witness['id']} {witness['source']} {witness['target']}"
            if "increment" in witness:
                line += f" {witness['increment']}"
            lines.append(line)
    return "\n".join(lines) + "\n"


def actual(program, folder, data):
    reference = validate(program)
    observed = {}
    for name, expected in reference.items():
        file = folder / ("gs04-alias-" + name.replace(":", "-") + ".txt")
        values = [uint32(int(line)) for line in file.read_text(encoding="ascii").splitlines()]
        if len(values) != len(expected):
            raise ValueError(f"alias witness {name} word count differs")
        observed[name] = values
    return observed


def verify(program, data, events, api, *, pre_constants=False):
    reference = validate(program)
    return handoffs.verify(data, events, api, program["shape"], program["layout"], reference=reference,
                           pre_constants=pre_constants)
