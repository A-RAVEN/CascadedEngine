"""Independent public-command and content oracle for the scaling replay."""
from collections import Counter
from functools import lru_cache

from gpu_sync import require


MASK = (1 << 64) - 1
IMAGE = {"image", "sampled", "stagger-image", "sampled-stagger"}
QUEUE = {"queue", "queue-independent"}


def graph_count(kind):
    return 4 if kind in QUEUE else 3 if kind == "burst" else 1


@lru_cache(maxsize=None)
def stream_hash(length, seed):
    h = 14695981039346656037
    for i in range(length):
        h = ((h ^ ((i + seed + (i // 256) * 17) & 255)) * 1099511628211) & MASK
    return h


def moments(start, first, length):
    """sum(x), sum((output_word_index + 1) * x) for a consecutive run of uints."""
    require(0 <= first and first + length <= 1 << 32, "oracle range crosses uint overflow")
    triangular = length * (length - 1) // 2
    value = length * first + triangular
    return value, (start + 1) * value + first * triangular + length * (length - 1) * (2 * length - 1) // 6


def workload(case, g):
    kind, size, n, height, seed = (case[k] for k in ("kind", "size", "count", "height", "seed"))
    ops, bands = [], []
    stages = 0

    def op(label, i=0, src=None, dst=None, off=0, amount=0, parameter=0):
        ops.append((label, i, src, dst, off, amount, parameter))

    def data(i, dst, length, pad=False):
        if pad and length % 4:
            op("upload", i, dst=dst, off=length - length % 4, amount=4)
        op("upload", i, dst=dst, amount=length)

    def base(i):
        return seed + 65537 * i

    out = f"out{g}"
    total = weighted = words = 0
    if kind in IMAGE:
        sampled = "sampled" in kind
        if sampled:
            op("output", dst=out, amount=n * 1024)
        data(0, "vertices", 36)
        for i in range(n):
            op("image", i, dst=f"image{i}", amount=size * height * 16)

        def draw(i, second):
            w = size // 3
            op("loadDraw" if second else "clearDraw", i, "vertices", f"image{i}", size-w if second else 0, w, height)

        def sample(i):
            if sampled:
                op("sample", i, f"image{i}", out, i * 1024, 1024)

        if "stagger" in kind:
            for i in range(n):
                draw(i, False)
                draw(i, True)
                sample(i)
        else:
            for second in (False, True):
                for i in range(n):
                    draw(i, second)
            for i in range(n):
                sample(i)
        stages = 1 + n * (2 + sampled)
        if sampled:
            for j in range(n * 256):
                sx = (2 * (j % 16) + 1) * size // 32
                clear = 32 + (seed + 37 * (j // 256)) % 192
                px = 0xff0000ff if sx < size // 3 or sx >= size - size // 3 else 0xffff0000 + clear
                total += px
                weighted += (j + 1) * px
            words = n * 256
    elif kind in QUEUE:
        length = size * n
        data(g, f"initial{g}", length)
        op("output", dst=out, amount=length)
        chain = kind == "queue"
        op("dispatch", g, f"out{g-1}" if chain and g else f"initial{g}", out, 0, length, g+1)
        bias = (g+1) * (g+2) // 2 if chain else g+1
        bands.append((0, length, base(0 if chain else g), bias))
        stages = 2
    else:
        raw = kind == "transfer"
        lengths = [height if kind in ("mixed", "mixed-grouped") and i % 2 else
                   256 if kind == "burst" and g == 1 else size for i in range(n)]
        offsets, offset = [], 0
        for length in lengths:
            offsets.append(offset)
            offset += (length + 3) // 4
        if not raw:
            op("output", dst=out, amount=offset * 4)
        order = list(range(n))
        if kind == "mixed-grouped":
            order.sort(key=lambda i: i % 2)

        def allocate(i):
            length = lengths[i]
            stride = 1 if raw and length % 4 else 4
            op("alloc", i, dst=f"input{i}", amount=length if raw else (length+3)//4*4, parameter=stride)
            data(i, f"input{i}", length, not raw)

        if kind != "lifetime":
            for i in order:
                allocate(i)
        if not raw:
            for i in order:
                if kind == "lifetime":
                    allocate(i)
                src = i % max(1, n//4) if kind == "frequency-hot" else i
                value = base(src)
                if kind.startswith("frequency"):
                    data(src, f"input{src}", lengths[src], True)
                    value += 17 * (i+1)
                op("dispatch", src, f"input{src}", out, offsets[i] * 4, lengths[src], i+1)
                bands.append((offsets[i], lengths[src], value, i+1))
        # CurrentTransfer coalesces adjacent ScheduleData calls into one graph stage.
        if raw:
            stages = 1
        elif kind.startswith("frequency") or kind == "lifetime":
            stages = 2 * n
        else:
            stages = 1 + (n if kind == "live-together" else 1)
    for offset, size_bytes, initial, increment in bands:
        full, tail = divmod(size_bytes, 4)
        v, w = moments(offset, initial + increment, full)
        total += v
        weighted += w
        words += full + bool(tail)
        if tail:
            value = ((initial + full) & ((1 << (8 * tail)) - 1)) + increment
            total += value
            weighted += (offset + full + 1) * value
    counts = Counter(op[0] for op in ops)
    work = dict(ops=len(ops), stages=stages, uploads=counts["upload"],
                draws=counts["loadDraw"] + counts["clearDraw"], dispatches=counts["dispatch"] + counts["sample"],
                uploadBytes=sum(op[5] for op in ops if op[0] == "upload"),
                streamHash=stream_hash(size * n, seed) if kind == "transfer" else 0)
    return ops, work, dict(words=words, sum=total & MASK, weighted=weighted & MASK, mismatch=0, verified=int(words > 0))


def check_ops(rows, model, resources):
    require(len(rows) == len(model), "operation count")
    for serial, (row, (name, i, src, dst, offset, size, parameter)) in enumerate(zip(rows, model)):
        require([row[k] for k in ("seq", "op", "id", "offset", "bytes", "parameter")] ==
                [serial, name, i, offset, size, parameter], f"operation {serial} public command")
        for field, key in (("source", src), ("destination", dst)):
            actual = row[field]
            if key is None:
                require(actual == 0, f"operation {serial} spurious {field}")
            elif key in resources:
                require(actual == resources[key], f"operation {serial} {field} binding {key}")
            else:
                require(actual and actual not in resources.values(), f"operation {serial} duplicate {field} identity")
                resources[key] = actual
