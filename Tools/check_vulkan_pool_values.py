"""Verify the first graph's Vulkan pool predicate trace against fixed fixtures."""

_MAX = (1 << 64) - 1


def _group(first, second, third, eligible, pair, all_types, same_class=1, dedicated=0):
    return dict(kind="group", first=first, second=second, third=third, eligible=eligible,
                same_class=same_class, dedicated=dedicated, pair=pair, all=all_types)


def _reuse(ok, **changes):
    row = dict(kind="reuse", size=128, align=64, types=2, type=1, props=2,
               base=64, capacity=4096, needs_mapped=1, mapped=1, retired=1, ok=ok)
    row.update(changes)
    return row


def _append(used, capacity, base, size, align, offset=None):
    return dict(kind="append", used=used, capacity=capacity, base=base, size=size, align=align,
                offset=_MAX if offset is None else offset, ok=int(offset is not None))


EXPECTED = {
    "share": _group(7, 6, 3, 7, 6, 2),
    "disjoint": _group(1, 2, 3, 7, 0, 0),
    "pairwise_only": _group(3, 6, 5, 7, 2, 0),
    "missing_required_properties": _group(7, 7, 2, 1, 1, 0),
    "different_classes": _group(7, 7, 7, 7, 7, 0, same_class=0),
    "dedicated_required": _group(7, 7, 7, 7, 7, 0, dedicated=1),
    "legacy_pool": _reuse(1),
    "different_type": _reuse(0, type=0),
    "bad_base": _reuse(0, base=32),
    "unmapped": _reuse(0, mapped=0),
    "not_host_visible": _reuse(0, props=1),
    "in_flight": _reuse(0, retired=0),
    "too_small": _reuse(0, capacity=127),
    "unmapped_device_local": _reuse(1, props=1, needs_mapped=0, mapped=0),
    "image_missing_device_local": _reuse(0, needs_mapped=0, mapped=0),
    "padding_and_exact_end": _append(33, 128, 64, 64, 64, 64),
    "align_absolute_base": _append(17, 96, 32, 32, 64, 32),
    "no_room_after_padding": _append(33, 127, 64, 64, 64),
    "used_outside": _append(129, 128, 64, 1, 1),
    "empty_append": _append(0, 128, 0, 0, 64),
    "invalid_alignment": _append(0, 128, 0, 1, 3),
    "largest_exact_end": _append(10, 64, _MAX - 64, 54, 1, 10),
    "base_plus_capacity_overflow": _append(0, 65, _MAX - 64, 1, 1),
    "rounding_overflow": _append(_MAX - 1, _MAX, 0, 1, 64),
    "end_overflow": _append(_MAX - 1, _MAX, 0, 2, 1),
}


def verify(events):
    seen = set()
    for row in events:
        if row.get("tag") != "pool_value":
            continue
        name = row.get("case")
        if row.get("g") != 1 or name not in EXPECTED or name in seen:
            raise ValueError(f"unexpected or repeated Vulkan pool value {name!r} in graph {row.get('g')}")
        observed = {key: value for key, value in row.items() if key not in ("tag", "case", "g")}
        if observed != EXPECTED[name]:
            raise ValueError(f"Vulkan pool value {name}: expected {EXPECTED[name]}, got {observed}")
        seen.add(name)
    if missing := EXPECTED.keys() - seen:
        raise ValueError(f"missing Vulkan pool values: {', '.join(sorted(missing))}")
    return len(seen)
