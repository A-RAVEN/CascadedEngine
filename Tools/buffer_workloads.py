"""Versioned logical workloads. No physical addresses, candidate decisions or expected gains."""
import hashlib
import json
import random

from gpu_sync import require

PHASES = ["warm", "cold", "steady", "verify", "release", "refill", "drain", "different", "same", "forward", "gate", "retirement"]
ROUTES = {"A": ["heat"], "B": ["life"], "C": ["size"], "D": ["heat", "life", "size"]}
BUDGET = dict(timeout=180, maxEvents=100000, maxRequests=16384, maxBytes=256 << 20,
              maxWords=32 << 20, traceParts=128, partEvents=4096, outputBytes=1 << 30)


def digest(obj):
    return hashlib.sha256(json.dumps(obj, sort_keys=True, separators=(",", ":")).encode()).hexdigest()


def generate(kind, pressure, controlled, seed, scale=1):
    rng = random.Random(seed)
    family = kind[0]
    rounds = 20 if pressure else (6 if family == "C" else 3)
    steps, roles, live, hot = [], {}, {}, set()
    serial = peak = volume = 0
    epoch = 0

    def emit(op, i=0, a=0, b=0, c=0):
        steps.append([op, i, a, b, c])

    def phase(name):
        emit("phase", PHASES.index(name), epoch)

    def create(n, stride=80, heat=False, life=False, usage=34):
        nonlocal serial, peak, volume
        serial += 1
        i = serial
        roles[str(i)] = [int(heat), int(life)]
        emit("new", i, n, stride, usage)
        live[i] = n * stride
        volume += max(65536, live[i])
        peak = max(peak, volume)
        if heat:
            hot.add(i)
        if usage != 114:
            emit("write", i, 0, live[i]//4, rng.randrange(1, 1 << 30))
        return i

    def drop(items):
        nonlocal volume
        for i in items:
            emit("drop", i)
            volume -= max(65536, live.pop(i))
            hot.discard(i)

    def submit():
        emit("submit")
        emit("wait")

    def verify(items):
        phase("verify")
        for i in items:
            emit("verify", i)

    def patch(i):
        emit("write", i, rng.randrange(live[i]//4), 1, rng.randrange(1 << 30, 1 << 31))

    def retire(items):
        phase("release")
        drop(items)
        if controlled:
            emit("idle")
        emit("snap")

    phase("warm")
    emit("snap")
    warm = create(2)
    target = create(1, usage=114)
    submit()
    emit("read", warm, target, 0, 1)
    submit()
    emit("verify", target)
    drop([warm, target])
    emit("idle")
    # Boundary/usage sentinels run separately, outside the measured workload.
    if not pressure:
        for n, stride in [(4, 40), (2, 80), (3, 40), (5, 12), (8192, 4), (8193, 4),
                          (7, 4*rng.choice([11, 13, 17, 19, 23]))]:
            create(n, stride)
        create(5, 32, usage=50)
        submit()
        for i in live:
            emit("verify", i)
        emit("snap")
        drop(list(live))
        emit("idle")
    phase("cold")
    if family == "A":
        n = (1024 if pressure else 16) * scale
        length = rng.randrange(5, 13)
        out = create(1, usage=114)
        pairs = [(create(length), create(length, heat=True)) for _ in range(n//2)]
        submit()
        emit("snap")
        for epoch in range(rounds):
            cold, active = pairs[epoch % min(3, len(pairs))]
            offset = rng.randrange(80//4)  # PooledAsyncParams reads record zero.
            for name, src in [("different", cold), ("same", active)]:
                phase("gate")
                if controlled:
                    emit("idle")
                    emit("arm", 2)
                phase(name)
                emit("read", src, out, 0, 1)
                emit("submit")
                emit("write", active, offset, 1, rng.randrange(1 << 30, 1 << 31))
                emit("submit")
                if controlled:
                    emit("poll", 0)
                    emit("poll", 1, 20000000)
                    emit("open")
                emit("wait")
                if controlled:
                    emit("idle")
                    emit("close")
                verify([out, cold, active])
            phase("forward")
            emit("write", active, 0, 1, rng.randrange(1, 1 << 30))
            emit("submit")
            emit("read", active, out, 0, 1)
            emit("submit")
            emit("wait")
            verify([active, out])
            phase("steady")
            for _, i in pairs:
                patch(i)
            submit()
            # Equal-age cold/hot pairs leave and enter together.
            prev = pairs[-1]
            verify(prev)
            retire(prev)
            phase("refill")
            pairs[-1] = (create(length), create(length, heat=True))
            submit()
        verify(list(live))
    elif family == "B":
        n = (192 if pressure else 16) * scale
        length = rng.randrange(37, 47) if pressure else rng.randrange(170, 203)
        slots = 8 if pressure else 4
        out = create(n-n//slots, usage=114)
        batch = []
        for j in range(n):
            obj = create(length, life=j % slots == 0)
            if j % slots:
                batch.append(obj)
        for epoch in range(rounds):
            if epoch:
                phase("refill")
            submit()
            emit("snap")
            verify(batch + ([i for i in live if i != out and i not in batch] if epoch == 0 else []))
            phase("steady")
            if controlled:
                emit("idle")
                emit("arm", 1)
            for j, i in enumerate(batch):
                emit("read", i, out, j)
            emit("submit")
            phase("release")
            drop(batch)
            emit("snap")
            if controlled:
                emit("poll")
                emit("open")
                emit("wait")
                emit("snap")
                emit("idle")
                emit("close")
                emit("snap")
            phase("refill")
            batch = [create(length) for _ in batch]
            phase("retirement")
            if not controlled:
                emit("wait")
            verify([out])
        phase("refill")
        submit()
        verify(list(live))
    elif family == "C":
        width = (64 if pressure else 5) * scale
        depth = 4
        batches = []
        # All cohorts live exactly depth ticks. Ramp up and down to avoid truncation.
        for epoch in range(rounds+depth):
            if len(batches) and (epoch >= depth):
                verify(batches[0])
                retire(batches.pop(0))
            if epoch >= rounds:
                continue
            if epoch:
                phase("refill")
            batch = []
            for j in range(width):
                stride = 40 if kind == "Cf" else rng.choice([20, 40, 80, 160])
                batch.append(create(rng.randint(2, 24000//stride), stride))
            batches.append(batch)
            submit()
            emit("snap")
        require(not live, "cohort leak")
    else:
        n = (1024 if pressure else 24) * scale

        def mixed(j, long):
            return create(rng.randrange(64, 96) if j & 2 else rng.randrange(2, 8),
                          heat=bool(j & 1), life=long)

        resident, burst = [], []
        for j in range(n):
            long = bool(j & 4)
            (resident if long else burst).append(mixed(j, long))
        out = create(1, usage=114)
        submit()
        emit("snap")
        for epoch in range(rounds):
            phase("steady")
            emit("read", resident[0], out, 0, 1)
            emit("submit")
            for i in sorted(hot):
                patch(i)
            submit()
            verify(burst + [out])
            retire(burst)
            phase("refill")
            burst = [mixed(j, False) for j in range((32 if pressure else 8) * (1+epoch % 3))]
            submit()
            emit("snap")
        verify(list(live))
    phase("drain")
    drop(list(live))
    emit("idle")
    emit("snap")
    require(peak <= BUDGET["maxBytes"] and serial <= BUDGET["maxRequests"] and
            len(steps) <= BUDGET["maxEvents"], "input budget")
    return dict(version=1, kind=kind, pressure=pressure, controlled=controlled, seed=seed,
                rounds=rounds, warmups=1, peakBound=peak, roles=roles, steps=steps)


def suite(seed=84371):
    jobs, traces = [], {}
    for pos, kind in enumerate(["A", "B", "Cf", "Cm", "D"]):
        routes = ["exclusive", "current"] + ROUTES[kind[0]]
        for level, pressure, controlled in [("tiny", False, True), ("controlled", True, True),
                                             ("natural", True, False)]:
            key = kind + "-" + level
            traces[key] = generate(kind, pressure, controlled, seed + 101*pos + int(pressure))
            for route in routes + (["uniform"] if level == "tiny" else []):
                jobs.append([key, "detail", 0, route])
            if level == "natural":
                for cycle in range(len(routes)):
                    for route in routes[cycle:] + routes[:cycle]:
                        jobs.append([key, "time", cycle+1, route])
    return dict(version=1, seed=seed, budget=BUDGET, traces=traces, jobs=jobs)


def stream(trace):
    return ("GM09v1 %s %d\n" % (digest(trace), len(trace["steps"])) +
            "".join(" ".join(map(str, row)) + "\n" for row in trace["steps"]))


def constraints(trace, route):
    rows = []
    for op, obj, n, stride, usage in trace["steps"]:
        if op != "new":
            continue
        heat, life = trace["roles"][str(obj)]
        group = {"heat": heat, "life": life, "size": (n*stride-1).bit_length(), "uniform": 0}[route]
        rows.append(f"{n} {stride} {usage} {group}\n")
    return f"{len(rows)}\n" + "".join(rows)
