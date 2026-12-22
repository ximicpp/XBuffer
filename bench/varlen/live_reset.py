"""Persistent array vs fixed owner population. Serial comparison with G14 and G15."""
import csv
from pathlib import Path
import statistics as st
import subprocess as sp
import sys

from review_stable import HERE, MODES, pin

TAGS = ("slot", "g15", "current")
N = (65536, 131072)
FIELDS = "off n reuse wave reserve create write retire release trim live idle final".split()
METRICS = "first_ns warm_ns retire_ns fourth_ns all_ns trimmed_ns live_mib idle_mib final_mib".split()


def plan():
    for i in range(4):
        for n in N if i % 2 else N[::-1]:
            for m in MODES:
                jobs = [(t, u) for t in TAGS for u in (0, 1)]
                for t, u in jobs if (i + MODES.index(m)) % 2 else jobs[::-1]:
                    yield i, t, m, n, u


def measure(out, roots):
    out.mkdir()
    for t, root in zip(TAGS, roots, strict=True):
        for m in MODES:
            x = t + m
            flags = ["/EHsc"] if m == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
            sp.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/O2", "/MT", "/DNDEBUG", "/bigobj",
                    "/Zc:preprocessor", "/permissive-", *flags, "/I" + str(root),
                    "/Fo:" + x + ".obj", "/Fe:" + x + ".exe", HERE / "live_reset.cpp"], cwd=out, check=True)
    pin(6)
    with (out / "live_reset.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["turn", "tag", *FIELDS])
        for i, t, m, n, u in plan():
            output = sp.check_output([out / (t + m + ".exe"), str(n), str(u)], text=True)
            for line in csv.reader(output.splitlines()):
                w.writerow([i, t, *line])
            f.flush()


def summarize(path):
    groups = {}
    with path.open(newline="") as f:
        r = csv.reader(f)
        assert next(r) == ["turn", "tag", *FIELDS]
        for i, t, m, n, u in plan():
            totals, drops = [], []
            for wave in range(4):
                row = next(r)
                assert row[:2] == [str(i), t]
                a = dict(zip(FIELDS, map(int, row[2:]), strict=True))
                assert [a[k] for k in FIELDS[:4]] == [int(m == "off"), n, u, wave]
                assert a["retire"] > 0 and a["write"] > 0
                totals.append(sum(a[k] for k in ("create", "write", "retire")))
                drops.append(a["retire"])
                if wave == 1:
                    live, idle = [a[k] / 2**20 for k in ("live", "idle")]
            total = a["reserve"] + sum(totals) + a["release"]
            groups.setdefault((t, n, u), {})[i, m] = (
                totals[0] / n, sum(totals[1:3]) / (2*n), sum(drops[1:3]) / (2*n),
                totals[-1] / n, total / (4*n), (total + a["trim"]) / (4*n),
                live, idle, a["final"] / 2**20)
        assert next(r, None) is None
    table = [["tag", "n", "reuse", "metric", "median", "vs_clear_pct", "vs_slot_same_pct", "pairs"]]
    for (t, n, u), g in sorted(groups.items()):
        assert len(g) == 8
        for idx, key in enumerate(METRICS):
            def change(ref):
                return round(st.median(100 * (v[idx] / groups[ref][k][idx] - 1) for k, v in g.items()), 3)
            pct = [change((t, n, 0)), change(("slot", n, u))] if key.endswith("ns") else ["", ""]
            table.append([t, n, u, key, round(st.median(v[idx] for v in g.values()), 3), *pct, len(g)])
    return table


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 5:
        sys.exit("live_reset.py NEW_OUTPUT SLOT_HEADERS G15_HEADERS CURRENT_HEADERS")
    out, *roots = [Path(x).resolve() for x in sys.argv[1:]]
    measure(out, roots)
    with (out / "live_reset_summary.csv").open("x", newline="") as f:
        csv.writer(f, lineterminator="\n").writerows(summarize(out / "live_reset.csv"))
