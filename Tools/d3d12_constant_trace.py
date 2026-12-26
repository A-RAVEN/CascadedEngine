"""Cross-check actual constant uploads, CBVs and consumers for one-block dispatch fixtures."""
from collections import defaultdict

from gpu_sync import require, one, select


def verify_dispatch_constants(t, g, expected=None):
    rows = [e for e in t.events if e["g"] == g]
    dispatches = select(rows, "dispatch")
    if expected is None:
        expected = [4] * len(dispatches)  # TestSyncAlias has a single uint per dispatch.
    require(len(dispatches) == len(expected) and dispatches, "constant dispatch coverage")
    for tag in ("cbread", "cbview", "cbmap", "cbcopy"):
        require(len(select(rows, tag)) == len(dispatches), "incomplete " + tag)
    copies = defaultdict(list)
    by_resource = defaultdict(list)
    seen = set()
    sources = defaultdict(list)
    for op, size in zip(dispatches, expected):
        # Match the table immediately preceding this actual dispatch in its own list.
        key = t.key(op)
        prior = [e for e in rows if e.get("cmd") == key[1] and t.position[id(e)] < t.position[id(op)]]
        start = max((i+1 for i, e in enumerate(prior) if e["tag"] == "dispatch"), default=0)
        current = prior[start:]
        desc = one(select(current, "descriptor"), "descriptor")
        table = desc["table"]
        read = one(select(current, "cbread", table=table), "constant read")
        snap = read["snap"]
        require(snap and snap not in seen and table and t.before(desc, read), "duplicate constant consumer")
        seen.add(snap)
        view = one(select(rows, "cbview", snap=snap, table=table, slot=read["index"]), "constant table")
        copy = one(select(rows, "cbcopy", snap=snap), "constant copy")
        res, dst, src, offset = (copy[k] for k in ("res", "dst", "src", "offset"))
        width = copy["width"]
        length = (size+255)//256*256
        require(res and view["res"] == res and view["base"] == copy["base"] > 0 and
                view["addr"] == view["base"] + dst and view["addr"] % 256 == 0 and
                0 < size == copy["size"] <= length == view["size"] <= 65536 and
                0 <= dst <= width-length, "constant view address or extent")
        mapped = one(select(rows, "cbmap", snap=snap, src=src), "constant map")
        stage = one(select(rows, "cstage", res=src, offset=offset, size=size), "constant staging")
        require(src and mapped["begin"] == offset >= 0 and mapped["end"] == offset+size <= stage["capacity"] and
                t.position[id(stage)] < t.position[id(mapped)] < t.position[id(copy)], "constant source address")
        sources[src].append((offset, offset+size))
        bind = one(select(rows, "bind", cmd=copy["cmd"], res=res, internal=1, usage=32, write=1,
                          offset=dst, size=size, batch=copy["batch"]), "copied range")
        require(bind["heap"] and bind["end"]-bind["begin"] >= width and bind["cycle"], "constant placement")
        copies[res].append((dst, dst+length, copy, bind))
        by_resource[res].append(op)
    for src, spans in sources.items():
        ordered = sorted(spans)
        require(all(x[1] <= y[0] for x, y in zip(ordered, ordered[1:])), "staging overlap")
    pages = []
    for res, slices in copies.items():
        bars = select(rows, "barrier", kind=1, res=res)
        begin = one(select(bars, "barrier", after=1024), "constant copy entry")
        end = one(select(bars, "barrier", before=1024, after=2), "constant copy exit")
        first = slices[0][3]
        width = slices[0][2]["width"]
        require(len(select(rows, "bind", res=res, usage=32)) == len(slices) and len(bars) == 2 and
                begin["dst"] & 512 and end["src"] & 512 and end["dst"] & 129 and
                all(b["offset"] == 0 and b["size"] >= width for b in bars), "constant transitions")
        cursor = 0
        for lo, hi, copy, bind in sorted(slices, key=lambda s: s[0]):
            require(cursor == lo and width == copy["width"] and
                    all(first[k] == bind[k] for k in ("batch", "heap", "begin", "end", "cycle", "obj")) and
                    t.before(begin, bind) and t.before(bind, copy) and t.before(copy, end), "constant page slices")
            cursor = hi
        readers = by_resource[res]
        require(cursor == width and all(t.before(end, d) for d in readers), "constant not ready")
        # These fixtures have one queue per page. A missing order is never inferred from CPU log order.
        last = one([d for d in readers if all(d is e or t.before(e, d) for e in readers)], "last constant reader")
        pages.append((first, begin, last))
    return pages
