"""Run G20 and the last two G21 common programs in all six orders per link and exception mode."""
import csv
from itertools import permutations
import json
from pathlib import Path
from statistics import median
import sys

from compare import pin, run
from review_stable import MODES, PADS, digest

MS = 15
ORDERS = list(permutations(("g20", "fourth", "fifth")))


def order():
    for turn in range(6):
        for i in range(len(PADS)):
            pad = PADS[(turn + i) % len(PADS)]
            for mode in MODES if (turn + i) % 2 else MODES[::-1]:
                for label in ORDERS[(turn + PADS.index(pad) + int(mode == "on")) % len(ORDERS)]:
                    tag = "g20" if label == "g20" else "g21"
                    yield turn, pad, mode, label, f"default_common_{tag}_{mode}_{pad}.exe"


def measure(output, fourth, fifth):
    pin(6)
    with output.open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("turn pad mode build image case elapsed reps batch check".split())
        for t, pad, mode, label, exe in order():
            file = (fourth if label == "fourth" else fifth) / exe
            data = run(file, MS)
            assert data["no_exceptions"] == (mode == "off") and len(data["timings"]) == 21
            h = digest(file)
            for case, timing in data["timings"].items():
                w.writerow([t, pad, mode, label, h, case, *timing])
            f.flush()


def check(output, fourth, fifth):
    data, work = {}, {}
    with output.open() as f:
        rows = csv.DictReader(f)
        for t, pad, mode, label, exe in order():
            h = (fourth if label == "fourth" else fifth)["images"][exe][0]
            for i in range(21):
                r = next(rows)
                assert list(r.values())[:5] == list(map(str, (t, pad, mode, label, h)))
                case = r["case"]
                elapsed, reps, batch, gold = (int(r[k]) for k in ("elapsed", "reps", "batch", "check"))
                assert elapsed >= MS * 1000000 and min(reps, batch) > 0
                assert work.setdefault(case, (batch, gold)) == (batch, gold)
                group = data.setdefault((case, mode, t, pad), {})
                assert label not in group
                group[label] = elapsed / reps / batch
        assert next(rows, None) is None and len(work) == 21
    for m in MODES:
        for case in sorted(work):
            group = [g for (k, mode, _, _), g in data.items() if (k, mode) == (case, m)]
            assert len(group) == 24
            print(m, case, "fourth / G20, fifth / G20, fifth / fourth %",
                  *(round(median(100 * (g[b] / g[a] - 1) for g in group), 2)
                    for a, b in (("g20", "fourth"), ("g20", "fifth"), ("fourth", "fifth"))))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 4:
        sys.exit("usage: proxy_decision.py NEW.csv FOURTH_IMAGES FIFTH_IMAGES")
    out, *images = (Path(p).resolve() for p in sys.argv[1:])
    measure(out, *images)
    check(out, *(json.loads((p / "manifest.json").read_text()) for p in images))
