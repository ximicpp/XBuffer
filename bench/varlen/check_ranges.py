"""Verify the G16 fixed-range evidence bundle against the previous grouped revision."""
import csv
from pathlib import Path
import sys

if __name__ != "__main__" or not __debug__ or len(sys.argv) > 2:
    sys.exit("usage: python check_ranges.py [RESULTS_DIRECTORY]")
results = Path(__file__).resolve().parent / "results"
root = Path(sys.argv[1]) if len(sys.argv) == 2 else results / "g16c"


def rows(filename):
    with (root / filename).open(newline="") as f:
        return list(csv.DictReader(f))


# The shared range reports all bytes assigned to the owner, less the
# prefix. The logical limit and the number of enabled pages must match.
pressure = rows("pressure.csv")
old = [x for x in pressure if x["tag"] == "g15"]
new = [x for x in pressure if x["tag"] == "g16"]
assert len(old) == len(new) == 48
changes = 0
for a, b in zip(old, new, strict=True):
    expected = dict(a, tag="g16")
    if a["bounded"] == a["stable"] == "1":
        assert a["reserved"] == "53184"
        expected["reserved"] = "65472"
        changes += 1
    assert b == expected, (a, b)
    if b["stable"] == "1" or b["bounded"] == "0":
        assert b["moves"] == b["whole_bytes"] == b["layouts"] == b["layout_bytes"] == "0"
assert changes == 12
assert (root / "growth.csv").read_bytes() == (results / "g16b/growth.csv").read_bytes()
assert len(rows("growth.csv")) == 18

pages = rows("range_pages.csv")
assert len(pages) == 18
for i, r in enumerate(pages):
    width = 8192 << (i // 2)
    limit = width - 64 if i % 2 else width // 2 - 63
    assert int(r["limit"]) == limit and int(r["width"]) == width
    enabled = (limit + 64 + 4095) // 4096
    assert int(r["initial_pages"]) == 2 and int(r["full_pages"]) == 2 * enabled
    assert int(r["first_retired"]) == 1 + enabled and int(r["all_retired"]) == 0

live = [r for r in rows("mass_mem.csv") if r["tag"] == "g16"]
assert len(live) == 12 * 2 * 7
for r in live:
    n, cap, cycle = map(int, (r["count"], r["limit"], r["cycle"]))
    if r["phase"] == "live":
        stride = 1 << (cap + 63).bit_length() if cap else 1 << 22
        assert int(r["used"]) == 72 * n
        assert int(r["committed"]) == n * min(stride, 4096)
        slack = int(r["mapped"]) - n * stride
        if not cap and n == 131072:
            assert 0 <= slack <= cycle * (64 << 20) and not slack % (4 << 20)
        else:
            assert not slack
    elif r["phase"] == "trim":
        assert r["mapped"] == r["committed"] == r["idle"] == "0"
print("48 pressure cases, 18 traces, 18 range boundaries and 168 memory snapshots checked")
