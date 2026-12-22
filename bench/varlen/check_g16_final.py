"""Replay the closing Windows measurements from the archived raw data."""
from collections import Counter
import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

import density
import host_storage
import owner_hints
from check_controls import repeats
from check_host_pages import mass_pairs
from check_hot import read, replay_tails
from check_lengths import operations


def verify_population(root):
    # The closing sweep repeats both default populations. See g16w
    # for the complete size and explicit capacity matrix.
    density.CASES = [(65536, 0), (131072, 0)]
    mass_pairs(root)
    with TemporaryDirectory() as td:
        work = Path(td)
        for name in density.FIELDS:
            shutil.copyfile(root / f"mass_{name}.csv", work / f"{name}.csv")
        density.summary(work)
        for name in ("summary", "comparison"):
            assert read(work, name) == read(root, "mass_" + name)
    rows = read(root, "mass_mem")
    assert len(rows) == 2 * 3 * 2 * 7
    for r in rows:
        if r["tag"] == "g14":
            continue
        n = int(r["count"])
        if r["phase"] == "live":
            assert int(r["used"]) == n * 72 and int(r["committed"]) == n * 4096
            slack = int(r["mapped"]) - n * 4194304
            if n == 131072 and r["tag"] == "g16":
                assert 0 <= slack <= int(r["cycle"]) * (64 << 20) and not slack % 4194304
            else:
                assert not slack
        if r["phase"] == "trim":
            assert r["idle"] == r["mapped"] == r["committed"] == "0"
    host_storage.LIMITS = [0]
    host_storage.check(root)


def verify_ordinary(root):
    manifest = json.loads((root / "raw.json").read_text())["manifest"]
    for tag in ("g15", "g16"):
        hashes = {r["header"]: r["sha256"] for r in read(root, "headers") if r["tag"] == tag}
        assert hashes == manifest["headers"][tag]
    with TemporaryDirectory() as td:
        replay = Path(td) / "ordinary"
        driver = Path(__file__).with_name("review_g14.py")
        subprocess.run([sys.executable, "-B", driver, root, "--g16", "--replay", replay], check=True)
        for name in ("pairs", "summary"):
            assert read(replay, name) == read(root, name)
    operations(root)


def main(root):
    code = read(root, "code")
    assert len(code) == 46 and len({(r["family"], r["file"]) for r in code}) == len(code)
    for row in code:
        assert row["prior_sha256"] == row["current_sha256"] and row["identical"] == "1"
    hints = read(root, "hint_assembly")
    for tag in ("before", "after"):
        for mode in ("off", "on"):
            image = f"{tag}_{mode}_0.exe"
            ops = [r["instruction"].split()[0] for r in hints if r["image"] == image]
            assert ops[-1] == "ret"
            assert ops.count("prefetcht0") == (2 if tag == "after" else 0)
            assert ops.count("prefetchw") == (1 if tag == "after" else 0)
    checks = read(root, "verification")
    assert len(checks) == 26 and all(r["outcome"] == "pass" for r in checks)
    for mode in ("off", "on"):
        refused = read(root, "refusal_" + mode)
        assert [(int(r["limit"]), int(r["owners"]), r["result"]) for r in refused] == [
            (cap, n, "ok") for cap in (256, 960, 4194240) for n in (2, 130, 264)]
        budgets = read(root, "demand_" + mode)
        assert [(r["case"], int(r["parameter"]), int(r["owners"])) for r in budgets] == (
            [("refusal", 0, 2049)] + [("refusal", i, 1025) for i in range(1, 6)]
            + [("workers", 8, 2056)] * 5 + [("handoff", 2, 2048)])
    for name in ("pressure", "growth"):
        assert read(root, name) == read(root.parent / "g16w", name)
    assert len(read(root, "growth")) == 18
    assert Counter(r["tag"] for r in read(root, "pressure")) == {"main": 20, "g15": 48, "g16": 48}
    repeats(root, ((0, "g15"), (960, "g14")))
    repeats(root / "slots", ((0, "g14"), (256, "g14")))
    verify_ordinary(root)
    replay_tails(root, 2048)
    verify_population(root)
    owner_hints.check(root)
    print("G16 controls, population, operations, growth and hints verified")


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python check_g16_final.py RESULTS_DIRECTORY")
    main(Path(sys.argv[1]))
