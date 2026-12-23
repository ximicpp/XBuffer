"""G21. Recheck the full exception-enabled program in balanced alternating order."""
import csv
import hashlib
import json
from pathlib import Path
import re
from statistics import median
import subprocess
import sys

import compare
from nested_layout import positions
from nested_proxy import MS
from nested_trace import G21
from review_stable import digest, PADS


def order():
    for t in range(10):
        for i in range(len(PADS)):
            pad = PADS[(t + i) % len(PADS)]
            j = (2 * t + i) % len(G21)
            tags = G21[j:] + G21[:j]
            for tag in tags if (t + i) % 2 else tags[::-1]:
                yield t, pad, tag, f"default_common_{tag}_on_{pad}.exe"


def loop(exe):
    import pefile
    pos = positions(exe.with_suffix(".exe.map"))
    begin, = (v for k, v in pos.items() if k.startswith("??$warm@$00@@"))
    end = min(v for v in pos.values() if v > begin)
    with pefile.PE(str(exe), fast_load=True) as image:
        text, = (s.get_data() for s in image.sections if s.Name.rstrip(b"\0") == b".text")
    # Confirmed against dumpbin for these three MSVC builds. Include the backward jl.
    back, = (i for i in range(begin, end) if text[i:i + 2] == b"\x0f\x8c"
             and text[i - 4:i - 1] in (b"\xff\xc7\x3b", b"\xff\xc3\x3b"))
    stop = back + 6
    start = stop + int.from_bytes(text[back + 2:stop], "little", signed=True)
    assert begin <= start < back
    return start, stop - start, hashlib.sha256(text[start:stop]).hexdigest()


def listing(images, path):
    # Retain byte offsets and text of both actual linked loops. Omit
    # dumpbin's line wrapping for instructions longer than seven bytes.
    with path.open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["tag", "offset", "instruction"])
        for tag in G21[1:]:
            exe = images / f"default_common_{tag}_on_0.exe"
            start, size, _ = loop(exe)
            base = 0x140001000 + start
            text = subprocess.check_output(["dumpbin", "/nologo", "/disasm",
                                            f"/range:0x{base:X},0x{base + size - 1:X}", exe],
                                           text=True, errors="replace")
            for line in text.splitlines():
                if match := re.match(r"^\s*([0-9A-F]+):\s+(?:[0-9A-F]{2} +)+(.+)$", line):
                    w.writerow([tag, int(match[1], 16) - base, " ".join(match[2].split())])


def measure(images, path):
    compare.pin(6)
    with path.open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("turn pad tag name image start length loop elapsed reps batch check".split())
        for turn, pad, tag, name in order():
            exe = images / name
            data = compare.run(exe, MS)
            assert not data["no_exceptions"] and len(data["timings"]) == 21
            w.writerow([turn, pad, tag, name, digest(exe), *loop(exe), *data["timings"]["hot_proxy"]])
            f.flush()


def success_path(code, tag, shape):
    # Static path for the measured plain increment. G20 takes "control
    # present". G21 takes "type matches" and "control nonnull". In both
    # builds version and nonnull guards succeed. Ignore initial string
    # setup and error blocks even when they are inside the backedge span.
    offsets = [int(r["offset"]) for r in code]
    assert offsets == sorted(set(offsets)) and offsets[0] == 0 and offsets[-1] + 6 == shape[1]
    instructions = {int(r["offset"]): r["instruction"] for r in code}
    # The key-first variant skips the second null test on the fast path.
    taken = {23} if tag == "g20" else {25} if instructions[25].startswith("jne ") else {25, 45}
    following = dict(zip(offsets, offsets[1:] + [shape[1]], strict=True))
    at, nbytes, visited = 0, 0, set()
    while True:
        assert at not in visited
        visited.add(at)
        parts = instructions[at].split()
        assert parts[0] != "call"
        nbytes += following[at] - at
        if parts[0] == "jl":
            assert at == offsets[-1] and int(parts[1], 16) == 0x140001000 + shape[0]
            break
        if parts[0] == "jmp" or at in taken:
            assert parts[0] in ("jmp", "je", "jne")
            at = int(parts[1], 16) - 0x140001000 - shape[0]
        else:
            at = following[at]
    assert taken <= visited and sum(instructions[i].startswith("add dword ptr [") for i in visited) == 1
    print(tag, "backedge span", shape[1], "success bytes, instructions", nbytes, len(visited))
    return nbytes, len(visited)


def check(path, manifest):
    samples, shapes = {}, {}
    with path.open() as f:
        for row, (turn, pad, tag, name) in zip(csv.DictReader(f), order(), strict=True):
            assert [row[k] for k in ("turn", "pad", "tag", "name")] == [str(turn), str(pad), tag, name]
            assert row["image"] == manifest["images"][name][0]
            shape = int(row["start"]), int(row["length"]), row["loop"]
            assert len(bytes.fromhex(shape[2])) == 32 and shape[0] > 0
            assert shapes.setdefault((pad, tag), shape) == shape
            ns, reps, batch, gold = (int(row[k]) for k in ("elapsed", "reps", "batch", "check"))
            assert ns >= MS * 1000000 and reps > 0 and batch == 8192 and gold == 33558528
            samples.setdefault((turn, pad), {})[tag] = ns / reps / batch
    for pad in PADS:
        assert shapes[pad, "g19"] == shapes[pad, "g20"]
        assert shapes[pad, "g20"][1] == 219 and shapes[pad, "g21"][1] == shapes[0, "g21"][1] > 0
    with path.with_name("loops.csv").open() as f:
        rows = list(csv.DictReader(f))
    for tag in G21[1:]:
        code = [r for r in rows if r["tag"] == tag]
        success_path(code, tag, shapes[0, tag])
    print("hot_proxy on, ns", *(round(median(v[t] for v in samples.values()), 4) for t in G21))
    for a, b in (("g19", "g20"), ("g19", "g21"), ("g20", "g21")):
        ratios = {k: 100 * (v[b] / v[a] - 1) for k, v in samples.items()}
        print(b, "vs", a, "paired %", round(median(ratios.values()), 3), "wins",
              sum(v < 0 for v in ratios.values()), len(ratios), "by pad",
              *(round(median(v for k, v in ratios.items() if k[1] == p), 3) for p in PADS))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 3:
        sys.exit("usage: proxy_repeat.py IMAGES OUT.csv")
    build, out = map(Path, sys.argv[1:])
    listing(build, out.with_name("loops.csv"))
    measure(build, out)
    check(out, json.loads((build / "manifest.json").read_text()))
