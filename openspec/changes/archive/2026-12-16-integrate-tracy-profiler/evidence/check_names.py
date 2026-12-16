"""Read the metadata of this experiment's local Tracy 0.12.2 Zstd captures."""
import io
import json
from pathlib import Path
import sys

import zstandard


def names(path):
    # Tracy 0.12.2 Worker::Write packs platform identity, topology and crash info
    # before frame sets and the string tables. Only decode the first 64 KiB block.
    with path.open("rb") as stream:
        if stream.read(6) != b"tr\xfdP\x01\x04":
            raise ValueError("not a Tracy four-stream Zstd capture")
        block = stream.read(int.from_bytes(stream.read(4), "little"))
    data = io.BytesIO(zstandard.ZstdDecompressor().decompressobj().decompress(block))

    def read(n):
        value = data.read(n)
        if len(value) != n:
            raise ValueError("metadata exceeds first block")
        return value

    def number():
        return int.from_bytes(read(8), "little")

    if read(8) != b"tracy\x00\x0c\x02":
        raise ValueError("unexpected Tracy version")
    read(74)
    read(number())
    read(number())
    read(16)
    read(number())
    for _ in range(number()):
        read(4)
        for _ in range(number()):
            read(4)
            for _ in range(number()):
                read(4)
                read(4 * number())
    read(28)
    frames = []
    for _ in range(number()):
        key = number()
        continuous = read(1)[0]
        n = number()
        read((12 if continuous else 20) * n)
        if key:
            frames.append((key, n))
    strings = {number(): read(number()).decode("utf-8", errors="replace") for _ in range(number())}
    lookups = {number(): number() for _ in range(number())}
    threads = {number(): number() for _ in range(number())}
    return dict(frames={strings[lookups[k]]: n for k, n in frames},
                threads=sorted({strings[v] for v in threads.values()}))


if __name__ == "__main__":
    folder = Path(sys.argv[1])
    summary = json.loads((folder / "summary.json").read_text())
    output = {}
    for label, case in {"cpu": summary["cpu"], **summary["graphs"]}.items():
        result = names(folder / (case["traceSha256"] + ".tracy"))
        print(label, result, file=sys.stderr)
        if label == "cpu":
            if "Trace Worker" not in result["threads"] or result["frames"].get("Trace.Frame") != 1:
                sys.exit("missing CPU frame or thread name")
        elif result["frames"].get("Viewport") != case["frames"]:
            sys.exit("viewport frame count mismatch")
        output[label] = result
    print(json.dumps(output, indent=2))
