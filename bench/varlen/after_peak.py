"""MSVC x64. Test shrinking demand and a second thread under a shared idle budget."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median
import subprocess

from mass import HERE, MODES, digest, pin

TAGS = ("slot", "stable", "before", "after")
PHASES = ("peak", "steady", "peer0", "peer1", "peer2", "peer_trim", "host_trim")
N = 65536
# Width, total operations on the first thread after peak, owners on the second.
CASES = ((1, 1 << 20, 1024), (2, 1 << 20, 1024), (8, 1 << 23, 8192),
         (128, 1 << 21, 2048), (2048, 1 << 20, 512), (N, N * 3, 8192))
KEY = "width mode turn position tag"
FIELDS = "phase n operations ns hits misses idle idle_commit idle_map private ws no_exceptions"
METRICS = ("peak_ns", "steady_ns", "host_idle_mib", "host_private_mib", "peer_hits",
           "peer_ns", "combined_private_mib", "host_trim_ms", "peer_trim_ms", "all_ms")


def trial(exe, mode, case, peak=N):
    text = subprocess.check_output([exe, str(peak), *map(str, case)], text=True)
    data = [dict(zip(FIELDS.split(), line, strict=True)) for line in csv.reader(text.splitlines())]
    assert [r["phase"] for r in data] == list(PHASES)
    assert all(int(r["no_exceptions"]) == (mode == "off") for r in data)
    return data


def prepare(build, roots):
    build.mkdir()
    images = {}
    for mode in MODES:
        for tag, root in zip(TAGS, roots, strict=True):
            name = f"{tag}_{mode}"
            flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
            subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                            "/bigobj", "/O2", "/MT", "/DNDEBUG", *flags, "/I" + str(root.resolve()),
                            "/Fo:" + name + ".obj", "/Fe:" + name + ".exe", HERE / "after_peak.cpp"],
                           cwd=build, check=True)
            exe = build / (name + ".exe")
            trial(exe, mode, (2, 2048, 64), 512)
            images[name] = digest(exe)
    (build / "manifest.json").write_text(json.dumps(images, indent=2))


def measure(build, out):
    out.mkdir()
    pin(6)
    for name, sha in json.loads((build / "manifest.json").read_text()).items():
        assert digest(build / (name + ".exe")) == sha
    with (out / "after_peak.csv").open("x", newline="") as f:
        w = csv.DictWriter(f, (KEY + " " + FIELDS).split(), lineterminator="\n")
        w.writeheader()
        for case in CASES:
            for turn in range(4):
                order = TAGS[turn:] + TAGS[:turn]
                for mode in (MODES if turn % 2 else MODES[::-1]):
                    for pos, tag in enumerate(order if mode == "off" else order[::-1]):
                        for row in trial(build / f"{tag}_{mode}.exe", mode, case):
                            w.writerow(dict(width=case[0], mode=mode, turn=turn, position=pos, tag=tag, **row))
            f.flush()
            print(case, flush=True)
    check(out, write=True)


def metrics(data, case, tag):
    width, ops, peer = case
    assert [r["phase"] for r in data] == list(PHASES)
    a = {r["phase"]: {k: int(r[k]) for k in FIELDS.split()[1:]} for r in data}
    assert [r["operations"] for r in a.values()] == [N, ops, peer, peer, peer, 0, 0]
    assert [r["n"] for r in a.values()] == [N, width, peer, peer, peer, 0, 0]
    peak, host, other = a["peak"], a["steady"], a["peer2"]
    if tag != "slot":
        assert peak["idle"] == N and peak["misses"] == N
        assert host["hits"] == ops and host["misses"] == 0
        assert a["peer0"]["misses"] == peer
        assert not a["peer_trim"]["idle"] and not a["host_trim"]["idle"]
    if tag in ("before", "after"):
        reclaimed = 0
        if width < N and (tag == "after" or width == 1):
            reclaimed = min(ops // 1024, ops // width)
        assert host["idle"] == N - reclaimed
        assert host["idle_commit"] == host["idle"] * 4096
        assert host["idle_map"] == host["idle"] * (4 << 20)
        for label in ("peer1", "peer2"):
            assert a[label]["hits"] == min(peer, reclaimed + 1)
            assert a[label]["misses"] + a[label]["hits"] == peer
    return (peak["ns"] / N, host["ns"] / ops, host["idle_commit"] / 2**20,
            host["private"] / 2**20, other["hits"], other["ns"] / peer,
            other["private"] / 2**20, a["host_trim"]["ns"] / 1e6,
            a["peer_trim"]["ns"] / 1e6, sum(r["ns"] for r in a.values()) / 1e6)


def check(out, write=False):
    with (out / "after_peak.csv").open(newline="") as f:
        rows = list(csv.DictReader(f))
    assert len(rows) == len(CASES) * 8 * len(TAGS) * len(PHASES)
    table = [["width", "ops", "peer", "tag", *METRICS]]
    for case in CASES:
        for tag in TAGS:
            values = []
            for mode in MODES:
                batches = [r for r in rows if (int(r["width"]), r["tag"], r["mode"]) == (case[0], tag, mode)]
                assert sorted(int(r["position"]) for r in batches if r["phase"] == "steady") == list(range(4))
                assert all(int(r["no_exceptions"]) == (mode == "off") for r in batches)
                for turn in range(4):
                    run = [r for r in batches if int(r["turn"]) == turn]
                    values.append(metrics(run, case, tag))
            table.append([*case, tag, *[round(median(v), 3) for v in zip(*values, strict=True)]])
    path = out / "after_peak_summary.csv"
    if write:
        with path.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(table)
    with path.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, row)) for row in table]
    print(f"Verified {len(rows)} phases and {len(table)-1} summaries")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", nargs=4, type=Path, metavar=("G14", "G15", "BEFORE", "AFTER"))
    action.add_argument("--measure", type=Path)
    action.add_argument("--check", action="store_true")
    args = parser.parse_args()
    if not __debug__:
        parser.error("keep assertions enabled")
    if args.prepare:
        prepare(args.build.resolve(), args.prepare)
    elif args.measure:
        measure(args.build.resolve(), args.measure)
    else:
        check(args.build.resolve())
