#!/usr/bin/env python3
"""Add up the callgrind dumps of one slg_bench run (-DSLG_IR_COUNT=1 -DSLG_IR_PER_STAGE=1, SLG_IR_DUMP=1).

usage: agg_slg_ir.py <run-dir> <skip-cycles>     JSON on stdout

<run-dir> holds cg.out.* (one dump per collected stage call; its "desc: Trigger" line names the
stage key) and raw.jsonl (the bench's own rows). The result:
  ir       stage key -> instructions summed over the collected calls
  regions  stage key -> number of collected calls
  bytes    metric -> the bench's byte and count rows summed over cycles >= <skip-cycles>
"""
import collections
import json
import os
import sys

run_dir, skip = sys.argv[1], int(sys.argv[2])
ir, regions = collections.Counter(), collections.Counter()
for name in os.listdir(run_dir):
    if not name.startswith("cg.out."):
        continue
    key = total = None
    with open(os.path.join(run_dir, name), errors="replace") as f:
        for line in f:
            if line.startswith("desc: Trigger: Client Request: "):
                key = line.split("Client Request: ", 1)[1].strip()
            elif line.startswith(("summary:", "totals:")):
                total = int(line.split()[1])
                break
    if key is None or total is None:
        continue
    ir[key] += total
    regions[key] += 1
if not ir:
    sys.exit(f"{run_dir}: no per-stage dumps (is the binary built with SLG_IR_PER_STAGE and run with SLG_IR_DUMP=1?)")

meta, cycles, counts = None, set(), collections.Counter()
raw = os.path.join(run_dir, "raw.jsonl")
if os.path.exists(raw):
    for line in open(raw):
        row = json.loads(line)
        if "meta" in row:
            meta = row["meta"]
        elif row.get("cycle", -1) >= skip:
            cycles.add(row["cycle"])
            if "bytes" in row:
                counts[row["metric"]] += row["bytes"]
json.dump({"meta": meta, "measured_cycles": sorted(cycles), "ir": dict(sorted(ir.items())),
           "regions": dict(sorted(regions.items())), "bytes": dict(sorted(counts.items()))}, sys.stdout, indent=1)
print()
