#!/usr/bin/env python3
"""Join complexity_bench's instruction-count output with its callgrind dumps.

usage: agg_character_ir.py <run-dir> <iterations>     JSON on stdout

<run-dir> holds run.txt (the bench's table; with CC_IR set the value of a measured operation is
the number of its dump) and cg.out.* (dumps named ir_<number>). The result is
workload -> library -> metric -> instructions per iteration; wire_* rows are bytes, as printed.
"""
import json
import os
import sys

run_dir, iters = sys.argv[1], int(sys.argv[2])
ir = {}
for name in os.listdir(run_dir):
    if not name.startswith("cg.out."):
        continue
    key = total = None
    for line in open(os.path.join(run_dir, name), errors="replace"):
        if line.startswith("desc: Trigger: Client Request: "):
            key = line.split("Client Request: ", 1)[1].strip()
        elif line.startswith(("summary:", "totals:")):
            total = int(line.split()[1])
            break
    if key and key.startswith("ir_") and total is not None:
        ir[int(key[3:])] = total
if not ir:
    sys.exit(f"{run_dir}: no dumps (is the binary built with CC_IR_COUNT and run with CC_IR=<n>?)")

out = {}
for line in open(os.path.join(run_dir, "run.txt")):
    if line.startswith("#") or not line.strip():
        continue
    # put(): "%-10s %-16s %-20s %10.1f"
    workload, metric, lib, value = line[:10].strip(), line[11:27].strip(), line[28:48].strip(), float(line[48:].strip())
    cell = out.setdefault(workload, {}).setdefault(lib, {})
    cell[metric] = value if metric.startswith("wire_") else ir[int(value)] / iters
json.dump(out, sys.stdout, indent=1)
print()
