"""Replay native allocation outcomes independently from buffer intents and live intervals."""

from collections import Counter

from gpu_sync import require


CAPACITY = 65536
READ_UPLOAD = 34


def shape(count, stride, usage):
    size = count * stride
    if not count or not stride or size >= 1 << 64 or usage & 2 and (
            count >= 1 << 32 or stride > 2048 or stride % 4):
        return "invalid"
    if usage != READ_UPLOAD:
        return "usage"
    if 2 * size > CAPACITY:
        return "capacity"
    return None


def unit(stride):
    return stride // (stride & -stride)


def holes(entries):
    end = 0
    for row in sorted(entries, key=lambda e: e["offset"]):
        yield end, row["offset"]
        end = row["offset"] + row["reserved"]
    yield end, CAPACITY


def can_fit(entries, size, stride):
    return any(start + (-start % stride) + size <= end for start, end in holes(entries))


def replay(mode, events, samples):
    requests, serial, live, pages, closed, sealed = {}, Counter(), {}, {}, set(), set()
    observed, peak, ns, reasons = [], Counter(), Counter(), Counter()
    stopped = set()
    snapshots = iter(samples.values())
    created = requested = 0
    for row in events:
        tag = row["tag"]
        if tag == "pool_snapshot":
            s = next(snapshots, None)
            require(s and s["bufferGeneration"] == row["gen"], "snapshot trace identity or count")
            inventory = {x["id"]: (p["id"], x["offset"], x["bytes"], x["reserved"], x["stride"], x["count"])
                         for p in s["persistentPages"] for x in p["slices"]}
            require(inventory == {sid: tuple(e[k] for k in ("page", "offset", "size", "reserved", "stride", "count"))
                                  for sid, e in live.items()}, "snapshot/trace live placement mismatch")
            require(all(p["sealed"] == (p["id"] in sealed) for p in s["persistentPages"]), "snapshot seal mismatch")
            totals = [e for e in s["events"] if e["source"] == "d3d12-structured-slice"]
            require(sum(e["requested"] for e in totals) == requested and
                    sum(e["created"] for e in totals) == created, "cumulative slice history mismatch")
        elif tag == "pool_free":
            entry = live.pop(row["slice"], None)
            require(entry and entry["offset"] == row["offset"] and row["page"] == entry["page"], "unknown release")
            del pages[row["page"]][row["slice"]]
        elif tag == "pool_page_close":
            require(not pages.pop(row["page"], {}) and row["page"] not in closed, "premature or duplicate close")
            closed.add(row["page"])
        elif tag == "pool_seal":
            require(row["page"] in pages, "sealing missing page")
            sealed.add(row["page"])
            first = next(iter(pages[row["page"]].values()))
            stopped.add((first["pool"], first["gen"]))
        elif tag in ("pool_request", "pool_buffer", "pool_error"):
            owner = row["pool"], row["gen"]
            key = owner + (row["request"],)
            if tag == "pool_request":
                serial[owner] += 1
                require(all(owner) and serial[owner] == row["request"], f"request sequence {key}")
                requests[key] = row
                continue
            intent = requests.pop(key, None)
            require(intent and row["ns"] >= 0, f"missing request or timing {key}")
            count, stride, usage = (intent[k] for k in ("count", "stride", "usage"))
            expected = shape(count, stride, usage)
            if mode == "native" and row["request"] in (1, 3):
                require(tag == "pool_error", f"native failure swallowed {key}")
                continue
            if expected == "invalid":
                require(tag == "pool_error" and row["reason"] == expected, f"invalid descriptor escaped {key}")
                continue
            require(tag == "pool_buffer" and (row["count"], row["stride"], row["usage"]) == (count, stride, usage)
                    and row["size"] == row["reserved"] == count * stride, f"wrong request outcome {key}")
            observed.append(row)
            if not expected:
                if mode == "exclusive":
                    expected = "disabled"
                elif mode == "growth" and row["request"] == 1:
                    expected = "allocation_failure"
                elif owner in stopped:
                    expected = "sealed"
            require(bool(row["pooled"]) == (expected is None), f"unjustified placement {key}")
            if expected:
                require(row["reason"] == expected and not row["offset"], f"unjustified fallback {key}")
                continue
            page, sid, base, length = (row[k] for k in ("page", "slice", "offset", "size"))
            u = unit(stride)
            require(page not in closed | sealed and base % stride == 0 and base + length <= CAPACITY
                    and row["allocated"] >= CAPACITY, f"bad interval {key}")
            if page not in pages:
                same = []
                for rows in pages.values():
                    if not rows:
                        continue
                    ref = next(iter(rows.values()))
                    require(ref["res"] != row["res"] and (not row["heap"] or ref["heap"] != row["heap"] or
                            row["start"] + row["allocated"] <= ref["start"] or
                            ref["start"] + ref["allocated"] <= row["start"]), f"physical overlap {key}")
                    if unit(ref["stride"]) == u and (ref["pool"], ref["gen"]) == owner:
                        same.append(rows)
                require(not any(can_fit(rows.values(), length, stride) for rows in same), f"unnecessary page {key}")
                require(row["reason"] == ("no_fit" if same else "new_class"), f"wrong growth reason {key}")
                peak[u] = max(peak[u], len(same) + 1)
                pages[page] = {}
            else:
                ref = next(iter(pages[page].values()))
                require(row["reason"] == "reuse" and u == unit(ref["stride"]) and
                        all(row[k] == ref[k] for k in ("pool", "gen", "res", "allocated", "heap", "start")),
                        f"incompatible page {key}")
                require(all(base + length <= e["offset"] or e["offset"] + e["reserved"] <= base
                            for e in pages[page].values()), f"overlapping reservations {key}")
            pages[page][sid] = live[sid] = row
            requested += length
            created += 1
            ns[u] += row["ns"]
            reasons[row["reason"]] += 1
    require(not requests and not live and not pages and observed and next(snapshots, None) is None,
            "incomplete requests, snapshots or retirement")
    return dict(peakPages=dict(peak), createNs=dict(ns), reasons=dict(reasons))
