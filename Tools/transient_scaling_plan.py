"""Pre-registered public GPUGraph workloads and their process order."""
from dataclasses import asdict, dataclass


@dataclass(frozen=True)
class Case:
    name: str
    kind: str
    size: int
    count: int
    height: int = 1
    seed: int = 37
    rename: bool = False


def cases():
    for size, count in [(2048, n) for n in (1, 4, 5, 8, 9)] + [(6144, 1)]:
        for kind in ("image", "sampled"):
            yield Case(f"{kind}-{size}x{count}", kind, size, count, size)
    for kind in ("image", "sampled", "stagger-image", "sampled-stagger"):
        yield Case(kind + "-odd", kind, 317, 7, 193, 89)
    for size, count in ((80, 1000), (256, 1000), (1028, 1000), (124, 257), (137, 73)):
        yield Case(f"copy-{size}x{count}", "transfer", size, count)
        yield Case(f"copy-{size * count}x1", "transfer", size * count, 1)
    for size, count in ((80, 64), (1028, 64), (124, 17), (137, 13)):
        yield Case(f"consume-{size}x{count}", "buffer", size, count)
    yield Case("consume-renamed", "buffer", 124, 17, rename=True)
    yield Case("sampled-renamed", "sampled", 317, 7, 193, 89, True)
    for size in (65532, 65536, 65540):
        yield Case(f"boundary-{size}", "buffer", size, 5, seed=89)
    for kind in ("buffer", "lifetime", "frequency", "frequency-hot"):
        yield Case(kind + "-schedule", "live-together" if kind == "buffer" else kind, 252, 19, seed=113)
    for kind in ("mixed", "mixed-grouped"):
        yield Case(kind, kind, 124, 33, 2052, 113)
    for kind in ("queue", "queue-independent"):
        yield Case(kind, kind, 772, 5, seed=89)
    for size, count in ((60 * 1024, 17), (20 << 20, 4), (80 << 20, 1)):
        yield Case(f"burst-{size}x{count}", "burst", size, count, seed=89)
    yield Case("constants-64", "compute", 80, 64, seed=113)


def plan():
    scheduled = []
    # AB followed by BA for every input, reversing API order and input traversal
    # in the second sweep. Detailed observation gets its own independent pair.
    matrix = list(cases())
    for sweep, versions in enumerate((("old", "current"), ("current", "old"), ("old", "current"))):
        order = matrix if sweep != 1 else list(reversed(matrix))
        for index, case in enumerate(order):
            apis = ("d3d12", "vulkan") if (index + sweep) % 2 == 0 else ("vulkan", "d3d12")
            for api in apis:
                for version in versions:
                    key = f"{sweep}-{api}-{case.name}-{version}"
                    scheduled.append(dict(id=key, api=api, version=version, sweep=sweep,
                                          detail=sweep == 2, case=asdict(case)))
    return scheduled


def environment(entry):
    case = entry["case"]
    detail = str(int(entry["detail"]))
    env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1",
               CASCADED_GPU_MEMORY_STATS=detail, CASCADED_GPU_MEMORY_RUN=entry["id"],
               CASCADED_GPU_MEMORY_BACKEND=entry["api"], F_AUDIT_DETAIL=detail, F_AUDIT_REPS="3",
               F_AUDIT_RENAME=str(int(case["rename"])))
    if entry["detail"]:
        env["CASCADED_GPU_MEMORY_REPORT"] = "memory.json"
    for field in ("kind", "size", "count", "height", "seed"):
        env["F_AUDIT_" + field.upper()] = str(case[field])
    return env
