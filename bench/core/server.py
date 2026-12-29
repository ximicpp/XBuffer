#!/usr/bin/env python3
"""The strategy game server of bench/slg, against 2.x and against other libraries.

    server.py BASE verify     every format ends in the same state of the game
    server.py BASE score      the 15 cells below against its rivals and against 2.x, with the limits in limits.toml: XBuffer
                              has to win all but one of them against its rivals, and may take little more than 2.x in any
    server.py BASE memory     what the whole run takes as one process, with glibc and with jemalloc

BASE is a checkout of 2.x as for compare.py. With --core TREE, a checkout of v3/native, that version takes part too and is
not judged. The rivals zpp_bits and cista are fetched into the directory of --deps, at the
commits below. Protocol Buffers takes part in `memory` if protoc and its library are installed.
"""
import argparse
import concurrent.futures
import json
import os
import pathlib
import queue
import shutil
import statistics
import sys

import compare
import cost

SLG = compare.ROOT / "bench" / "slg"
LIMITS = compare.LIMITS["server"]
RIVALS = ("zpp_bits", "cista_unchecked")
SOURCES = {  # v4.7.6 and v0.16
    "zpp_bits": ("https://github.com/eyalz800/zpp_bits", "4a57ecd68a481c2cd6e7ee94aaf83282a735fded"),
    "cista": ("https://github.com/felixguendling/cista", "015b94e66c4c0d7c1ef29742383a024c84fbbba1"),
}
# The stages that each cell adds up, as bench/README.md explains them.
CELLS = {
    "A": ("A.req_encode", "A.req_decode", "A.res_encode", "A.res_decode", "A.apply"),
    "B": ("B.out_encode", "B.in_decode", "B.install"),
    "S": ("S.save_encode", "S.store_recv", "S.load_recv", "S.load_install"),
    "SD": ("SD.save_encode", "SD.store_recv"),
    **{key: (key,) for key in ("L.send", "EB.send", "LD.send", "UP.send", "UC.send",
                               "L.recv", "EBW.recv", "LDW.recv", "UPW.recv", "UCW.recv", "UL.recv")},
}
NOT_JUDGED = {
    **{key: (key,) for key in ("UL.send", "US.send", "USW.recv", "EB.recv")},
    **{f"{key} cold": (f"{key}.recv", f"{key}.apply") for key in ("LD", "UP", "UC")},
}
# What is compared: the program and its format. 2.x is there twice, because the new library clears removed content in marked
# messages, which players get, and in no others. A program with 2.x clears it in all messages or in none.
NEW, CORE, BASE, CLEARING = "xbuffer", "v3/native", "2.x", "2.x clearing"
CONTENDERS = {NEW: ("new", NEW), CORE: ("core", NEW), BASE: ("2x", "xbuffer_trusted"), CLEARING: ("2x-scrub", "xbuffer_trusted"),
              **{form: ("new", form) for form in (NEW + "_packed", *RIVALS, "protobuf")}}
UNMARKED_CELLS = ("A", "B")  # battles and migrations, which stay between servers
CASES = {"SLG_REUSE": "1", "SLG_CASES": "demo", "SLG_NATIVE_OFF": "1"}  # for the program of 2.x: the cases that are left here


def fetch(options):
    for name, (url, commit) in SOURCES.items():
        tree = options.deps / name
        if not (tree / ".git").exists():
            cost.execute(["git", "init", "-q", tree])
        if cost.execute(["git", "-C", tree, "rev-parse", "-q", "--verify", "HEAD", "--"], check=False).strip() != commit:
            cost.execute(["git", "-C", tree, "fetch", "-q", "--depth", "1", url, commit])
            cost.execute(["git", "-C", tree, "checkout", "-q", "--detach", commit])


def build(options):
    """slg_bench with XBuffer and its rivals, that of 2.x, without and with XBUFFER_SCRUB, and that of v3/native."""
    commands = []
    trees = [("new", compare.ROOT), ("2x", options.base), ("2x-scrub", options.base)]
    for name, tree in trees + ([("core", options.core)] if options.core else []):
        slg = tree / "bench" / "slg"
        sources, libraries = [slg / "bench" / "slg_bench.cpp"], ["-pthread"]
        if name.startswith("2x"):
            library = [f"-I{tree}", f"-DXBUFFER_SCRUB={int(name == '2x-scrub')}"]
        elif name == "core":
            library = [f"-I{tree / 'include'}"]
        else:
            library = [f"-I{options.new / 'include'}", "-DSLG_WITH_ZPP_BITS=1", "-isystem", options.deps / "zpp_bits",
                       "-DSLG_WITH_CISTA=1", "-isystem", options.deps / "cista" / "include"]
            if options.protobuf:
                cost.execute(["protoc", f"--cpp_out={options.out}", "-I", slg / "schema", slg / "schema" / "slg.proto"])
                library += ["-DSLG_WITH_PROTOBUF=1", f"-I{options.out}"]
                sources.append(options.out / "slg.pb.cc")
                libraries.append("-lprotobuf")
        includes = [f"-I{slg / part}" for part in ("include", "adapters", "bench")]
        commands.append([options.cxx[0], "-std=c++20", "-O3", "-DNDEBUG", *compare.ALIGNED, "-DSLG_WITH_XBUFFER=1", *library,
                         *includes, *sources, "-o", options.out / f"slg-{name}", *libraries])
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        list(pool.map(cost.execute, commands))


def start(options, contenders, mode, *arguments, core=None, heap=None):
    programs, forms = zip(*(CONTENDERS[name] for name in contenders))
    program = options.out / f"slg-{programs[0]}"
    environment = {**os.environ, **CASES, **({"LD_PRELOAD": str(heap)} if heap else {})}
    pin = ["taskset", "-c", core] if core is not None and shutil.which("taskset") else []  # macOS has no taskset
    return cost.execute([*pin, program, "--mode", mode, "--formats", ",".join(forms), *arguments], env=environment)


def measured(options, contender, mode, file, **place):
    """The rows of a run at scale M."""
    start(options, [contender], mode, "--scale", "M", "--cycles", options.cycles, "--out", file, **place)
    return [json.loads(line) for line in file.read_text().splitlines()]


def verify(options, report):
    """The program itself compares the formats that it has. 2.x is in another one."""
    lines = [line for contenders in ((*RIVALS, NEW, NEW + "_packed"), (BASE,), (CLEARING,), *([(CORE,)] if options.core else []))
             for line in start(options, contenders, "verify", "--scale", "S").splitlines() if line.startswith("cycle ")]
    states = {(line.split()[1], line.split("state=")[1].split()[0]) for line in lines}
    cycles = len({cycle for cycle, _ in states})
    report.head("verify", "formats", "cycles")
    report.row("the state of the game", len(lines) // cycles, cycles, value=len(states), limit=cycles)


def times(rows):
    """{key: {cycle: ns}}, without the first cycle, which warms up."""
    result = {}
    for row in rows:
        if "ns" in row and row["cycle"] > 0:
            result.setdefault(row["metric"], {})[row["cycle"]] = row["ns"]
    return result


def ratio(new, other, keys):
    """The median over the cycles of all batches, in each of which both had the same messages. One batch alone can be off by
    a half: a cell is the time of things that happen seldom, with nothing of them in the caches."""
    return statistics.median(sum(a[key][cycle] for key in keys) / sum(b[key][cycle] for key in keys)
                             for a, b in zip(new, other, strict=True) for cycle in a[keys[0]])


def score(options, report):
    raw = options.out / "slg-raw"
    shutil.rmtree(raw, ignore_errors=True)
    raw.mkdir()
    contenders = (NEW, BASE, CLEARING, *RIVALS, *([CORE] if options.core else []))
    runs = {contender: [None] * options.batches for contender in contenders}
    cores = queue.Queue()
    for core in range(1, 1 + options.cores):
        cores.put(core)

    def measure(job):
        batch, contender = job
        core = cores.get()
        runs[contender][batch] = times(measured(options, contender, "bench", raw / f"{contender.replace('/', '-')}-{batch}.jsonl", core=core))
        cores.put(core)

    # Those of a batch run side by side or one soon after the other, and every batch begins with another one.
    jobs = [(batch, contenders[(batch + i) % len(contenders)]) for batch in range(options.batches)
            for i in range(len(contenders))]
    with concurrent.futures.ThreadPoolExecutor(options.cores) as pool:
        list(pool.map(measure, jobs))
    report.head("score", "best rival", "ratio", "limit", "to 2.x", "limit", *(["to core"] if options.core else []))
    for cell, keys in {**CELLS, **NOT_JUDGED}.items():
        ratios = {name: ratio(runs[NEW], runs[name], keys) for name in contenders[1:]}
        rival = max(RIVALS, key=ratios.get)
        judged = cell in CELLS
        limits = {rival: compare.limit(cell, LIMITS["rivals"]),
                  BASE if cell in UNMARKED_CELLS else CLEARING: compare.limit(cell, LIMITS["time"])}
        report.row(cell, rival.split("_")[0], *(text for name, limit in limits.items()
                                                for text in (f"{ratios[name]:.2f}", f"{limit:.2f}" if judged else "-")),
                   *([f"{ratios[CORE]:.2f}"] if options.core else []),
                   value=max(ratios[name] / limit for name, limit in limits.items()), limit=1 if judged else None)


def memory(options, report):
    formats = (NEW, BASE, *([CORE] if options.core else []), *RIVALS, *(["protobuf"] if options.protobuf else []))
    heaps = [None] + ([cost.JEMALLOC] if cost.JEMALLOC else [])

    def bytes_of(job):
        heap, form = job
        file = options.out / f"slg-memory-{'jemalloc' if heap else 'glibc'}-{form.replace('/', '-')}.jsonl"
        return {row["metric"]: row["bytes"] for row in measured(options, form, "proc", file, heap=heap)}

    jobs = [(heap, form) for heap in heaps for form in formats]
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        results = dict(zip(jobs, pool.map(bytes_of, jobs)))
    for heap in heaps:
        least = min(results[heap, form]["PROC.rss"] for form in formats if form not in (NEW, BASE, CORE))
        report.head("jemalloc" if heap else "glibc", "MiB", "to rival", "limit", "tables")
        for form in formats:
            all_of_it, tables = (results[heap, form][f"PROC.{key}"] for key in ("rss", "pte"))
            worst = max(all_of_it / least / LIMITS["memory"], tables / all_of_it / LIMITS["page_tables"])
            report.row(form, f"{all_of_it / 2**20:.0f}", f"{all_of_it / least:.2f}",
                       f"{LIMITS['memory']:.2f}" if form == NEW else "-", f"{tables / all_of_it:.2%}",
                       value=worst, limit=1 if form == NEW else None)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("base", type=pathlib.Path)
    parts = {"verify": verify, "score": score, "memory": memory}
    parser.add_argument("what", nargs="+", choices=parts)
    compare.add_options(parser)
    parser.add_argument("--core", type=pathlib.Path, help="a checkout of v3/native")
    parser.add_argument("--deps", type=pathlib.Path, default=compare.ROOT / "build" / "bench-deps")
    parser.add_argument("--batches", type=int, default=9, help="processes per format")
    parser.add_argument("--cores", type=int, default=2, help="processes at the same time")
    parser.add_argument("--cycles", type=int, default=5, help="of the game, the first of which is not counted")
    options = compare.resolved(parser.parse_args())
    options.deps = options.deps.resolve()
    options.core = options.core and options.core.resolve()
    options.protobuf = "memory" in options.what and shutil.which("protoc") is not None
    fetch(options)
    build(options)
    report = cost.Report()
    for what in options.what:
        parts[what](options, report)
    if report.over:
        sys.exit(f"{report.over} over their limit")


if __name__ == "__main__":
    main()
