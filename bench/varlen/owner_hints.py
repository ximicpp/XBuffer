"""Win64 bulk access with the public hint, matched to an unhinted pass in each process."""
import argparse
import csv
import json
from pathlib import Path
import re
from statistics import median
import subprocess

from host_placements import link, name, plan
from host_storage import N, TAGS, digest, pin, prepare
from review_stable import MODES, PADS

HEAD = ("pad offset round position tag off count cap shuffled mask ahead wave "
        "create write read destroy").split()
METRICS = "create write read destroy pair full".split()
SUMMARY = ("shuffled mode phase baseline ref_ahead after_ahead metric ref_ns after_ns "
           "paired_pct faster pairs").split()


def schedule():
    for pad, turn, pos, tag, off, *_ in plan():
        # Preserve the same lead order for every member of a matched group.
        reverse = (turn + PADS.index(pad) + off) % 2
        for shuffled in ((0, 1) if turn % 2 else (1, 0)):
            leads = (8, 0, 8, 8, 0) if reverse else (0, 8, 0, 0, 8)
            yield [pad, turn, pos, tag, off, N, 0, shuffled, 7], leads


def measure(build, out):
    pin(6)
    images = json.loads((build / "manifest.json").read_text())
    for exe, (sha, _) in images.items():
        assert sha == digest(build / exe)
    out.mkdir()
    with (out / "owner_hints.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(HEAD)
        for (pad, turn, pos, tag, off, *args), leads in schedule():
            exe = name(tag, "off" if off else "on", pad)
            data = subprocess.check_output([build / exe, *map(str, [*args, *leads])], text=True, timeout=60)
            for row in csv.reader(data.splitlines()):
                w.writerow([pad, images[exe][1], turn, pos, tag, *row])
            if pos == len(TAGS) - 1 and args[2] == turn % 2:
                f.flush()
                print(turn, pad, off, flush=True)


def assembly(build, path):
    """Keep only the exported public hint from the same linked test images."""
    images = json.loads((build / "manifest.json").read_text())
    with path.open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(["image", "offset", "instruction"])
        for tag in ("before", "after"):
            for mode in MODES:
                exe = name(tag, mode, 0)
                assert digest(build / exe) == images[exe][0]
                symbols = (build / (exe + ".map")).read_text(errors="replace")
                start = int(re.search(r"^ 0001:\w+\s+hint_owner\s+([0-9a-fA-F]{16}) f", symbols, re.M)[1], 16)
                listing = subprocess.check_output(["dumpbin", "/disasm:nobytes",
                                                   f"/range:{start:#x},{start+128:#x}", build / exe], text=True)
                ops = []
                for pc, op in re.findall(r"^\s*([0-9A-F]{16}): (.+)$", listing, re.M):
                    ops.append(op.split()[0])
                    w.writerow([exe, int(pc, 16) - start, " ".join(op.split())])
                    if ops[-1] == "ret":
                        break
                assert ops[-1] == "ret"
                assert ops.count("prefetcht0") == (2 if tag == "after" else 0)
                assert ops.count("prefetchw") == (1 if tag == "after" else 0)


def check(out, save=False):
    offsets, samples = {}, {}
    with (out / "owner_hints.csv").open(newline="") as f:
        rows = csv.reader(f)
        assert next(rows) == HEAD
        for key, leads in schedule():
            pad, turn, pos, tag, off, _, _, shuffled, _ = key
            for wave, ahead in enumerate(leads):
                row = next(rows)
                assert len(row) == len(HEAD) and int(row[0]) == pad
                assert row[2:12] == list(map(str, [*key[1:], ahead, wave]))
                assert 0 <= int(row[1]) < 64
                assert offsets.setdefault((tag, off, pad), int(row[1])) == int(row[1])
                c, w, r, d = map(int, row[12:])
                assert min(c, w, r, d) > 0
                values = dict(zip(METRICS, (c, w, r, d, c + d, c + w + r + d), strict=True))
                samples.setdefault((shuffled, off, pad, turn, tag, int(wave > 0), ahead), []).append(values)
        assert next(rows, None) is None
    for tag in TAGS:
        for off in range(2):
            assert len({offsets[tag, off, pad] for pad in PADS}) == len(PADS)
    table = [SUMMARY]
    for shuffled in range(2):
        for mode in (*MODES, "all"):
            for warm in (0, 1):
                for old, lead, new_lead in ([(tag, i, i) for tag in TAGS[:-1] for i in (0, 8)]
                                            + ([("after", 0, 8)] if warm else [])):
                    for metric in METRICS:
                        def series(tag, ahead):
                            result = []
                            for off in range(2):
                                if mode != "all" and off != (mode == "off"):
                                    continue
                                for pad in PADS:
                                    for turn in range(4):
                                        key = (shuffled, off, pad, turn, tag, warm, ahead)
                                        if not warm and key not in samples:
                                            continue
                                        assert len(samples[key]) == warm + 1
                                        result.append(median(v[metric] for v in samples[key]) / N)
                            return result

                        x, y = series(old, lead), series("after", new_lead)
                        assert len(x) == len(y) == (8 if mode != "all" else 16) * (warm + 1)
                        changes = [100 * (b / a - 1) for a, b in zip(x, y, strict=True)]
                        table.append([shuffled, mode, "warm" if warm else "cold", old, lead, new_lead,
                                      metric, *(round(median(v), 3) for v in (x, y, changes)),
                                      sum(c < 0 for c in changes), len(changes)])
    path = out / "owner_hints_summary.csv"
    if save:
        with path.open("x", newline="") as f:
            csv.writer(f, lineterminator="\n").writerows(table)
    with path.open(newline="") as f:
        assert list(csv.reader(f)) == [list(map(str, row)) for row in table]
    print(sum(map(len, samples.values())), "waves and", len(table) - 1, "comparisons checked")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("directory", type=Path)
    action = p.add_mutually_exclusive_group(required=True)
    action.add_argument("--prepare", nargs=5, type=Path, metavar=("PADS", "G14", "G15", "BEFORE", "AFTER"))
    action.add_argument("--measure", type=Path)
    action.add_argument("--assembly", type=Path)
    action.add_argument("--check", action="store_true")
    args = p.parse_args()
    if not __debug__:
        p.error("enable assertions")
    if args.prepare:
        pads, *roots = args.prepare
        objects = args.directory.with_name(args.directory.name + "_objects")
        prepare(objects, roots, source="owner_hints.cpp")
        link(args.directory, objects, pads)
    elif args.measure:
        measure(args.directory, args.measure)
        check(args.measure, True)
    elif args.assembly:
        assembly(args.directory, args.assembly)
    else:
        check(args.directory)
