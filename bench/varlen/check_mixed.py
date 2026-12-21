"""Check measured mixed-limit hits, exact work, memory and timing balance."""
from collections import Counter
import csv
from pathlib import Path
from statistics import median
import sys

from mixed_limits import CYCLES, MODES, N, PATTERNS, TAGS

if __name__ != "__main__" or not __debug__:
    sys.exit("run with assertions enabled")
base = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent / "results/g16e"


def read(name):
    with (base / (name + ".csv")).open(newline="") as f:
        return list(csv.DictReader(f))


times, mem, summary = map(read, ("mixed_time", "mixed_mem", "mixed_summary"))
assert len(times) == 768 and len(mem) == 224 and len(summary) == 32
for pattern, widths in zip(PATTERNS, ((4096, 1024), (1024, 2048), (4096, 1024, 4096, 512), (1024, 4096)), strict=True):
    expected = N * sum(widths) // len(widths)
    for tag in TAGS:
        selected = [r for r in times if r["tag"] == tag and r["pattern"] == pattern]
        assert len(selected) == 48
        for cycle in range(CYCLES):
            batch = [r for r in selected if int(r["cycle"]) == cycle]
            for mode in MODES:
                group = [r for r in batch if r["mode"] == mode]
                assert sorted(int(r["turn"]) for r in group) == list(range(8))
                assert Counter(int(r["position"]) for r in group) == {i: 2 for i in range(4)}
            for row in batch:
                assert abs(float(row["pair"]) - float(row["create"]) - float(row["destroy"])) < 0.0002
                assert float(row["full"]) > float(row["pair"])
            if cycle == 1:
                continue
            total, = [r for r in summary if r["tag"] == tag and r["pattern"] == pattern and int(r["cycle"]) == cycle]
            for field in ("pair", "full", "create", "destroy", "create_batch99", "destroy_batch99", "trim_ns"):
                assert float(total[field]) == round(median(float(r[field]) for r in batch), 2)
        for mode in MODES:
            group = [r for r in mem if (r["tag"], r["pattern"], r["mode"]) == (tag, pattern, mode)]
            assert [r["phase"] for r in group] == ["live", "idle"] * CYCLES + ["trim"]
            for i, row in enumerate(group):
                if row["phase"] == "live":
                    assert int(row["used"]) == 72 * N
                if tag == "after":
                    trimmed = row["phase"] == "trim"
                    assert int(row["committed"]) == (0 if trimmed else expected)
                    assert int(row["misses"]) == N and int(row["hits"]) == N * min(i // 2, CYCLES - 1)
                    idle = row["phase"] == "idle"
                    assert int(row["idle"]) == (N if idle else 0)
                    assert int(row["idle_commit"]) == (expected if idle else 0)
                    if trimmed:
                        assert int(row["mapped"]) == int(row["resident"]) == 0
                if tag == "before" and pattern != "blocked" and row["phase"] == "idle":
                    assert int(row["hits"]) == i // 2 and int(row["idle"]) == 1
print("Checked 768 cycle timings, 32 summaries and 224 memory snapshots")
