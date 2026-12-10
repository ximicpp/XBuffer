#!/usr/bin/env python3
"""Median stage times of the timing batches of run_m4.sh.

usage: stage_medians.py <slg-run-dir>     TSV on stdout: tag, metric, kind, value

<slg-run-dir> holds head_<format>_<batch>.jsonl (application-level stages, SLG_NATIVE_OFF=1) and
native_xbuffer_trusted_<batch>.jsonl (the run with XBuffer's byte-level delta stages on). A row of
kind "ns" is a stage's total time per cycle: the median over the cycles of one process after the
first, then the median over the batches. A row of kind "bytes" is a byte or count row of the bench
per cycle (for example UP.deliveries, the messages of that link per cycle), by the same medians.
"""
import collections
import glob
import json
import os
import re
import statistics
import sys

run_dir = sys.argv[1]
per = collections.defaultdict(list)  # (tag, metric, kind) -> one median per batch
for path in sorted(glob.glob(os.path.join(run_dir, "*.jsonl"))):
    m = re.match(r"(?:head_(.+)|(native_xbuffer_trusted))_(\d+)\.jsonl$", os.path.basename(path))
    if not m:
        continue
    tag = m.group(1) or m.group(2)
    values = collections.defaultdict(list)
    for line in open(path):
        line = line.strip()
        if not line:
            continue
        row = json.loads(line)
        if row.get("cycle") == 0:
            continue
        for kind in ("ns", "bytes"):
            if kind in row:
                values[(row["metric"], kind)].append(float(row[kind]))
    for (metric, kind), v in values.items():
        per[(tag, metric, kind)].append(statistics.median(v))
batches = max((len(v) for v in per.values()), default=0)
print("tag\tmetric\tkind\tvalue")
for (tag, metric, kind) in sorted(per):
    v = per[(tag, metric, kind)]
    print(f"{tag}\t{metric}\t{kind}\t{statistics.median(v):.6g}" + ("" if len(v) == batches else f"\t# {len(v)} batches"))
