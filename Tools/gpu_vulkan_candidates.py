"""Reconcile GM-01 graph 1 native creation, binding and submitted command evidence."""
from gpu_sync import one, reject, require, select


def reconcile(rows, metrics, historical):
    n = 15 if historical else 5
    mode = one(select(rows, "place_mode"), "GM-01 placement")
    require(not mode["reserved"] and (mode.get("version", 1) == (1 if historical else 2)),
            "GM-01 placement mode")
    internal = select(rows, "bind", external=0)
    require(len(internal) == metrics["aliasBindings"] == n and
            metrics["aliasUnreferenced"] == n - 5, "GM-01 physical count")
    ids = {b["obj"] for b in internal}
    require(len(ids) == len({b["res"] for b in internal}) == n, "GM-01 object identity")
    for tag, fields in (("candidate", {}), ("temp_create", {"phase": 1}), ("temp_destroy", {}),
                        ("requirements", {}), ("temp_create", {"phase": 2})):
        records = select(rows, tag, **fields)
        require(len(records) == n and {e["obj"] for e in records} == ids, f"GM-01 {tag} count")
    external = select(rows, "bind", external=1)
    require(len(external) == len({e["obj"] for e in external}) == 4, "GM-01 external identities")
    used = {e["res"] for e in select(rows, "use")}
    require(len(used) == 9 and used == {e["res"] for e in external} | (used & {b["res"] for b in internal}),
            "GM-01 live set")
    for b in internal:
        obj = b["obj"]
        key = dict(obj=obj, kind=b["kind"])
        label = f"GM-01 g=1 obj={obj}"
        c = one(select(rows, "candidate", **key), label)
        probe = one(select(rows, "temp_create", phase=1, **key), label)
        dead = one(select(rows, "temp_destroy", res=probe["res"], **key), label)
        req = one(select(rows, "requirements", obj=obj), label)
        real = one(select(rows, "temp_create", phase=2, res=b["res"], **key), label)
        require(probe["res"] and b["res"] and b["heap"] and b["alias"] and
                b["end"] - b["start"] == req["size"] > 0 and req["types"] and
                req["align"] and b["start"] % req["align"] == 0, label + " native requirements")
        order = [rows.index(e) for e in (c, probe, dead, req, real, b)]
        require(order == sorted(order), label + " creation order")
        if not historical:
            batches = [u["batch"] for u in select(rows, "use", res=b["res"])]
            require(batches and c["first"] == b["first"] == min(batches) and
                    b["last"] == max(batches), label + " lifetime")
    vertex = one([b for b in internal if b["kind"] == 1 and b["res"] in used], "GM-01 vertex")["res"]
    images = {e["res"] for e in internal + external if e["kind"] == 2 and e["res"] in used}
    targets = select(rows, "attachment")
    require(len(images) == len(targets) == len({e["view"] for e in targets}) == 8 and
            {e["res"] for e in targets} == images, "GM-01 target identity")
    if not historical:
        begin = one(select(rows, "begin"), "GM-01 graph identity")
        signal = one(select(rows, "signal", q=1, ok=1), "GM-01 signal")
        require(len(select(rows, "publish")) == len(external), "GM-01 owner count")
        for binding in external:
            target = one(select(targets, "attachment", res=binding["res"]), "GM-01 external target")
            owner = binding["obj"]
            require(owner and binding.get("view") and target.get("owner") == owner and
                    target["view"] == binding["view"], "GM-01 external view/owner")
            published = one(select(rows, "publish", obj=owner, q=1, gen=begin["gen"], value=signal["value"]),
                            "GM-01 external publication")
            require(rows.index(signal) < rows.index(published), "GM-01 early publication")
    records = select(rows, "record")
    batches = {e["cmd"]: e["batch"] for e in records}
    require(len(batches) == len(records) == 5 and set(batches.values()) == set(range(5)) and
            set(batches) == {e["cmd"] for e in select(rows, "list", ok=1)}, "GM-01 submission")
    for target in targets:
        one(select(rows, "use", batch=batches[target["cmd"]], res=target["res"], write=1), "attachment write")
    upload = one(select(rows, "copy", dst=vertex, size=60), "GM-01 vertex upload")
    require(batches[upload["cmd"]] == 0 and
            sorted((e["batch"], e["write"]) for e in select(rows, "use", res=vertex)) ==
            [(0, 1), (1, 0), (2, 0), (3, 0), (4, 0)], "GM-01 vertex interval")
    commands = [e for e in rows if e["tag"] in ("vertex", "draw")]
    require(len(commands) == 14, "GM-01 seven draws")
    for a, d in zip(commands[::2], commands[1::2]):
        require(a["tag"] == "vertex" and a["res"] == vertex and d["tag"] == "draw" and
                a["cmd"] == d["cmd"] and d["count"] == 3 and d["instances"] == 1, "GM-01 vertex binding")
    require(sorted(batches[e["cmd"]] for e in commands[::2]) == [1, 1, 2, 2, 3, 3, 4],
            "GM-01 draw batches")


def verify_original(events, metrics, historical):
    rows = [e for e in events if e.get("g") == 1]
    reconcile(rows, metrics, historical)
    if historical:
        return
    reject(lambda: reconcile(rows, dict(metrics, aliasBindings=15), False), "physical count")
    for tag, field, reason in (("temp_create", "obj", "temp_create count"), ("vertex", "res", "vertex binding"),
                               ("attachment", "res", "target identity"), ("bind", "last", "lifetime")):
        event = select(rows, tag, **({"external": 0} if tag == "bind" else {}))[0]
        damaged = [dict(e, **{field: -1}) if e is event else e for e in rows]
        reject(lambda: reconcile(damaged, metrics, False), reason)
    external = select(rows, "bind", external=1)
    targets = [one(select(rows, "attachment", res=e["res"]), "GM-01 attachment") for e in external]
    for events, field in ((targets, "view"), (external, "obj")):
        damaged = rows.copy()
        a, b = events[:2]
        damaged[rows.index(a)] = dict(a, **{field: b[field]})
        damaged[rows.index(b)] = dict(b, **{field: a[field]})
        reject(lambda: reconcile(damaged, metrics, False), "external view/owner")
