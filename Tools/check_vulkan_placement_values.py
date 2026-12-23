"""Offline oracle for the Vulkan backend's pure-value placement traces."""


MAX_ADDRESS = (1 << 64) - 1


def _fit(ok, **changes):
    values = dict(kind="fit", size=64, align=64, types=2, type=1, props=2,
                  base=0, capacity=512, offset=0, needs_mapped=1, mapped=1,
                  required=0, preferred=0, dedicated=0, ok=ok)
    values.update(changes)
    return values


def _pair(ok, begin1, end1, begin2, end2, **changes):
    values = dict(kind="pair", heap1=1, begin1=begin1, end1=end1, buffer1=1,
                  heap2=1, begin2=begin2, end2=end2, buffer2=1, granularity=64, ok=ok)
    values.update(changes)
    return values


# Fixed inputs and expected outcomes keep the oracle independent of the
# implementation and distinguish a failed predicate from a changed fixture.
EXPECTED = dict(
    fits=_fit(1),
    exact_end=_fit(1, base=64, offset=448),
    size_outside=_fit(0, size=65, offset=448),
    offset_outside=_fit(0, offset=576),
    empty=_fit(0, size=0),
    zero_alignment=_fit(0, align=0),
    small=_fit(1, size=1, align=1, capacity=1),
    relative_unaligned=_fit(0, offset=1),
    high_alignment_bad_base=_fit(0, align=8192, base=4096, capacity=8192),
    high_alignment_adjusted=_fit(1, align=8192, base=4096, capacity=8192, offset=4096),
    highest_type=_fit(1, types=1 << 31, type=31),
    invalid_type=_fit(0, types=1, type=32),
    empty_type_mask=_fit(0, types=0),
    missing_host_visible=_fit(0, props=1),
    missing_mapping=_fit(0, mapped=0),
    mapping_optional=_fit(1, props=1, needs_mapped=0, mapped=0),
    dedicated_preferred=_fit(1, preferred=1),
    dedicated_required_shared=_fit(0, required=1, preferred=1),
    dedicated_required_standalone=_fit(1, required=1, preferred=1, dedicated=1),
    dedicated_base=_fit(0, base=64, required=1, preferred=1, dedicated=1),
    dedicated_offset=_fit(0, offset=64, required=1, preferred=1, dedicated=1),
    legacy_pool_fits=_fit(1, base=64, capacity=4096),
    legacy_pool_wrong_type=_fit(0, type=0, base=64, capacity=4096),
    legacy_pool_bad_base=_fit(0, base=32, capacity=4096),
    largest_end=_fit(1, align=1, base=MAX_ADDRESS - 64, capacity=64),
    allocation_end_overflow=_fit(0, size=1, align=1, base=MAX_ADDRESS - 64, capacity=65),
    binding_begin_overflow=_fit(0, size=1, align=1, base=MAX_ADDRESS - 64, capacity=128, offset=65),
    relative_end_overflow=_fit(0, size=2, align=1, capacity=MAX_ADDRESS, offset=MAX_ADDRESS - 1),
    different_heaps_same_offset=_pair(1, 0, 32, 0, 32, heap2=2, buffer2=0),
    same_heap_same_offset=_pair(0, 0, 32, 0, 32),
    same_heap_adjacent=_pair(1, 0, 32, 32, 64),
    same_heap_overlap=_pair(0, 0, 32, 31, 64),
    images_same_page=_pair(1, 0, 32, 32, 64, buffer1=0, buffer2=0),
    mixed_same_page=_pair(0, 0, 32, 32, 64, buffer2=0),
    mixed_same_page_reversed=_pair(0, 32, 64, 0, 32, buffer1=0),
    mixed_page_boundary=_pair(1, 0, 64, 64, 65, buffer2=0),
    mixed_page_boundary_reversed=_pair(1, 64, 65, 0, 64, buffer1=0),
    mixed_overlap=_pair(0, 0, 65, 64, 128, buffer2=0),
    mixed_byte_granularity=_pair(1, 0, 32, 32, 64, buffer2=0, granularity=1),
    empty_range=_pair(0, 0, 0, 32, 64),
    inverted_range=_pair(0, 32, 64, 16, 8),
    zero_granularity=_pair(0, 0, 32, 32, 64, buffer2=0, granularity=0),
)


def _rows(events):
    return [e for e in events if e.get("tag") == "placement_value" and e.get("g") == 1]


def verify(events):
    """Verify each first-graph case's inputs and observed result exactly once."""
    seen = set()
    for row in _rows(events):
        name = row.get("case")
        if name not in EXPECTED:
            raise ValueError(f"unexpected placement value case {name!r}")
        if name in seen:
            raise ValueError(f"duplicate placement value case {name}")
        seen.add(name)
        expected = EXPECTED[name]
        inputs = {k: v for k, v in row.items() if k not in ("tag", "g", "case", "ok")}
        expected_inputs = {k: v for k, v in expected.items() if k != "ok"}
        if inputs != expected_inputs:
            raise ValueError(f"placement value inputs {name}: expected {expected_inputs}, got {inputs}")
        if row.get("ok") != expected["ok"]:
            raise ValueError(f"placement value result {name}: expected {expected['ok']}, got {row.get('ok')}")
    if missing := EXPECTED.keys() - seen:
        raise ValueError(f"missing placement value cases: {', '.join(sorted(missing))}")
    return len(seen)


def negative_controls(events):
    """Verify that copies with damaged fixtures, verdicts or coverage fail."""
    rows = _rows(events)
    verify(rows)
    cases = {row["case"]: i for i, row in enumerate(rows)}
    controls = {
        "missing": (rows[1:], "missing placement value cases"),
        "duplicate": ([*rows, rows[0]], "duplicate placement value case"),
    }
    for field, case, new_value in (
        ("types", "legacy_pool_fits", 4),
        ("base", "high_alignment_adjusted", 4097),
        ("align", "exact_end", 1024),
        ("capacity", "exact_end", 511),
        ("heap2", "different_heaps_same_offset", 1),
        ("ok", "mixed_same_page", 1),
    ):
        copy = rows.copy()
        index = cases[case]
        copy[index] = dict(copy[index], **{field: new_value})
        reason = "result" if field == "ok" else "inputs"
        controls[field] = (copy, f"placement value {reason} {case}")
    for name, (damaged, reason) in controls.items():
        try:
            verify(damaged)
        except ValueError as error:
            if reason not in str(error):
                raise ValueError(f"unexpected placement value rejection {name}: {error}") from error
        else:
            raise ValueError(f"placement value negative control accepted: {name}")
    return list(controls)
