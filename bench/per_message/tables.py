#!/usr/bin/env python3
"""Per-message tables from a results directory of run_x86.sh (and, when present, of run_m4.sh).

usage: tables.py <results-dir> [--scale M]     Markdown on stdout

Reads  <results-dir>/x86-64/slg-ir/<scale>/<format>[.native].json    (agg_slg_ir.py)
       <results-dir>/x86-64/slg-ir/<scale>-default-glibc/...         (optional)
       <results-dir>/x86-64/slg-bytes/<scale>/<format>.jsonl         (optional)
       <results-dir>/x86-64/character-ir/seed*.json                  (optional, agg_character_ir.py)
       <results-dir>/apple-m4/slg_stage_medians.tsv                  (optional, stage_medians.py)

A link is a message kind of the game model with every timed stage it passes through: the sender's
write, the receiver's read or check, and applying it. Its cost per message is the sum of its stages
over the collected calls divided by the number of collected messages. The first stage key of a link
runs once per message; a later one may run more than once (A.res_decode is two timed calls for
XBuffer and cista, prefetch and receive, and one for the others), so stages are added up, not
averaged per call.
"""
import argparse
import collections
import json
import sys
from pathlib import Path

# link id -> (label, stage keys). bench/slg/README.md describes the cases and their stages.
LINKS = {
    "A": ("battle request and result, server to battle process and back", ["A.req_encode", "A.req_decode", "A.res_encode", "A.res_decode", "A.apply", "A.cleanup"]),
    "B": ("migration hop, whole player", ["B.out_encode", "B.in_decode", "B.install"]),
    "S": ("save and load, whole player", ["S.save_encode", "S.store_recv", "S.load_recv", "S.load_install"]),
    "SD": ("save of changed modules", ["SD.save_encode", "SD.store_recv"]),
    "L": ("login, whole player to the client", ["L.send", "L.recv"]),
    "EB": ("viewport snapshot to the client", ["EB.send", "EB.recv"]),
    "LD": ("own-state update, record-level patch", ["LD.send", "LD.recv", "LD.apply"]),
    "UP": ("viewport update at peace, record-level patch", ["UP.send", "UP.recv", "UP.apply"]),
    "UC": ("viewport update with battles, record-level patch", ["UC.send", "UC.recv", "UC.apply"]),
    "ULs": ("march order, client send", ["UL.send"]),
    "ULr": ("march order, server check and read", ["UL.recv"]),
}
# XBuffer's byte-level deltas for the three update links (rows of the .native runs).
NATIVE = {"LD": ["LN.diff", "LN.recv"], "UP": ["NP.send", "NP.diff", "NP.recv"], "UC": ["NC.send", "NC.diff", "NC.recv"]}
FORMATS = ["xbuffer_trusted", "xbuffer", "protobuf", "flatbuffers", "flatbuffers_noverify", "zpp_bits", "cista_unchecked", "cista", "cereal"]
# bytes: link -> (byte metric(s), count metric or scale field). zstd-3 is "<metric>_zstd" where the bench records it.
BYTES = {
    "A": (["A.req", "A.res"], "battles"), "B": (["B.out"], "migrants"), "S": (["S.player"], "migrants"), "SD": (["SD.modules"], "migrants"),
    "L": (["L.player"], "L.logins"), "EB": (["EB.window"], "EB.requests"), "LD": (["LD.patch"], "LD.patches"),
    "UP": (["UP.delta"], "UP.deliveries"), "UC": (["UC.delta"], "UC.deliveries"), "ULs": (["UL.order"], "UL.orders"),
}
NATIVE_BYTES = {"LD": "LN.delta", "UP": "NP.delta", "UC": "NC.delta"}
PER_CYCLE = {"S": {"battles": 64, "migrants": 32}, "M": {"battles": 512, "migrants": 256}, "L": {"battles": 2048, "migrants": 1024}}  # slg/trace.hpp


def load_ir(directory, name):
    p = directory / (name + ".json")
    return json.loads(p.read_text()) if p.exists() else None


def link_ir(run, keys):
    if run is None or any(k not in run["ir"] for k in keys):
        return None
    return sum(run["ir"][k] for k in keys) / run["regions"][keys[0]]


def load_bytes(path, skip=1):
    """Byte and count rows summed over the cycles after the first."""
    if not path.exists():
        return None, 0
    total, cycles = collections.Counter(), set()
    for line in path.read_text().splitlines():
        row = json.loads(line)
        if "meta" in row or row.get("cycle", 0) < skip or "bytes" not in row:
            continue
        cycles.add(row["cycle"])
        total[row["metric"]] += row["bytes"]
    return total, len(cycles)


def link_bytes(total, ncyc, scale, link, native=False, zstd=False):
    if total is None or link not in BYTES:
        return None
    metrics, count = BYTES[link]
    if native:
        metrics = [NATIVE_BYTES[link]]
    if zstd:
        metrics = [m + "_zstd" for m in metrics]
    if any(m not in total for m in metrics):
        return None
    n = PER_CYCLE[scale][count] * ncyc if count in ("battles", "migrants") else total[count]
    return sum(total[m] for m in metrics) / n if n else None


def num(v, digits=0):
    if v is None:
        return "-"
    return f"{v:,.{digits}f}"


def ratio(a, b):
    return "-" if a is None or b is None or b == 0 else f"{a / b:.1f}x" if a / b < 20 else f"{a / b:.0f}x"


def table(header, rows):
    out = ["| " + " | ".join(header) + " |", "|" + "|".join("---" if i == 0 else "---:" for i in range(len(header))) + "|"]
    out += ["| " + " | ".join(r) + " |" for r in rows]
    return "\n".join(out) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("results", type=Path)
    ap.add_argument("--scale", default="M")
    a = ap.parse_args()
    x86, scale = a.results / "x86-64", a.scale
    ir_dir = x86 / "slg-ir" / scale
    runs = {f: load_ir(ir_dir, f) for f in FORMATS}
    native = {f: load_ir(ir_dir, f + ".native") for f in ("xbuffer_trusted", "xbuffer")}
    if not runs["protobuf"] or not runs["xbuffer_trusted"]:
        sys.exit(f"{ir_dir}: protobuf.json and xbuffer_trusted.json are needed")
    meta = runs["xbuffer_trusted"].get("meta") or {}
    print(f"# Per-message results, bench/slg demo cases at scale {scale}\n")
    print(f"Generated by `bench/per_message/tables.py`. Instruction counts: x86-64, callgrind, cycles "
          f"{runs['xbuffer_trusted'].get('measured_cycles')} of {meta.get('cycles', '?')}, seed {meta.get('seed', '?')}. "
          "A link's count is the sum of its stages divided by the number of collected messages.\n")

    xb_bytes, ncyc = load_bytes(x86 / "slg-bytes" / scale / "xbuffer_trusted.jsonl")
    pb_bytes, _ = load_bytes(x86 / "slg-bytes" / scale / "protobuf.jsonl")

    # Apple M4 stage medians: tag -> (metric, kind) -> value per cycle
    m4, m4_path = collections.defaultdict(dict), a.results / "apple-m4" / "slg_stage_medians.tsv"
    if m4_path.exists():
        for line in m4_path.read_text().splitlines()[1:]:
            f = line.split("\t")
            if len(f) >= 4:
                m4[f[0]][(f[1], f[2])] = float(f[3])

    def m4_ns(tag, link, keys):
        t = m4.get(tag)
        if not t or any((k, "ns") not in t for k in keys):
            return None
        count = BYTES[link if link != "ULr" else "ULs"][1]
        n = PER_CYCLE[scale][count] if count in ("battles", "migrants") else t.get((count, "bytes"))
        return sum(t[(k, "ns")] for k in keys) / n if n else None

    # 1. Protocol Buffers pipeline -> XBuffer between trusted peers
    print("## Protocol Buffers pipeline and XBuffer\n")
    print("XBuffer rows are `xbuffer_trusted`: servers, storage and the downlink admit a peer's buffer, the uplink "
          "checks bounds. The three update links have two XBuffer rows: the same record-level patch as the other "
          "formats, carried as an XBuffer message, and the library's byte-level delta. Bytes are raw payload bytes "
          "per message." + (" Times are Apple M4 medians (see the results README)." if m4 else "") + "\n")
    header = ["link", "bytes PB", "bytes XB", "instr. PB", "instr. XB", "gain"] + (["ns PB (M4)", "ns XB (M4)", "gain"] if m4 else [])
    rows = []
    for link, (label, keys) in LINKS.items():
        variants = [(label, runs["xbuffer_trusted"], keys, False, "xbuffer_trusted")]
        if link in NATIVE:
            variants.append((label.split(",")[0] + ", XBuffer byte-level delta", native["xbuffer_trusted"], NATIVE[link], True, "native_xbuffer_trusted"))
        for lab, run, ks, nat, tag in variants:
            b, x = link_ir(runs["protobuf"], keys), link_ir(run, ks)
            blink = "ULs" if link == "ULr" else link
            row = [f"{link}: {lab}", num(link_bytes(pb_bytes, ncyc, scale, blink)), num(link_bytes(xb_bytes, ncyc, scale, blink, native=nat)),
                   num(b), num(x), ratio(b, x)]
            if m4:
                tb, tx = m4_ns("protobuf", link, keys), m4_ns(tag, link, ks)
                row += [num(tb), num(tx), ratio(tb, tx)]
            rows.append(row)
    print(table(header, rows))

    # 2. every format
    print("## Instructions per message, every format\n")
    print("`xbuffer_trusted`, `flatbuffers_noverify` and `cista_unchecked` trust the sender; `xbuffer`, `flatbuffers` "
          "and `cista` check every message; the decoders of the other formats check as they parse.\n")
    rows = []
    for link, (label, keys) in LINKS.items():
        rows.append([f"{link}: {label}"] + [num(link_ir(runs[f], keys)) for f in FORMATS])
        if link in NATIVE:
            rows.append([f"{link}: XBuffer byte-level delta"] + [num(link_ir(native.get(f), NATIVE[link])) if f in native else "" for f in FORMATS])
    print(table(["link"] + FORMATS, rows))

    # 3. per stage
    print("## Instructions per stage call\n")
    rows = []
    for link, (_, keys) in LINKS.items():
        for k in keys:
            rows.append([k] + [num(r["ir"][k] / r["regions"][k]) if r and k in r["ir"] else "-" for r in runs.values()])
        for k in NATIVE.get(link, []):
            rows.append([k + " (byte-level)"] + [num(native[f]["ir"][k] / native[f]["regions"][k]) if f in native and native[f] and k in native[f]["ir"] else "" for f in FORMATS])
    print(table(["stage"] + FORMATS, rows))

    # 4. default glibc
    dg_dir = x86 / "slg-ir" / f"{scale}-default-glibc"
    dg = {f: load_ir(dg_dir, f) for f in ("protobuf", "xbuffer_trusted", "xbuffer_trusted.native")}
    if dg["protobuf"] and dg["xbuffer_trusted"]:
        print("## With glibc's own copy thresholds\n")
        print("The same runs without the `GLIBC_TUNABLES` setting: large copies use `rep movsb`, which callgrind counts "
              "as one instruction per byte moved.\n")
        rows = []
        for link, (label, keys) in LINKS.items():
            run, ks = (dg["xbuffer_trusted.native"], NATIVE[link]) if link in NATIVE and dg["xbuffer_trusted.native"] else (dg["xbuffer_trusted"], keys)
            b, x = link_ir(dg["protobuf"], keys), link_ir(run, ks)
            rows.append([f"{link}: {label if ks is keys else label.split(',')[0] + ', XBuffer byte-level delta'}", num(b), num(x), ratio(b, x)])
        print(table(["link", "instr. PB", "instr. XB", "gain"], rows))

    # 5. bytes
    if xb_bytes is not None:
        print("## Bytes per message\n")
        print("Raw payload bytes, and bytes after zstd level 3 on each message where the bench records it "
              "(`slg_bench` built with `SLG_WITH_COMPRESSION`).\n")
        bformats = ["xbuffer_trusted", "protobuf", "flatbuffers", "zpp_bits", "cista_unchecked", "cereal"]
        totals = {f: load_bytes(x86 / "slg-bytes" / scale / (f + ".jsonl")) for f in bformats}
        rows = []
        for link, (label, _) in LINKS.items():
            if link not in BYTES:
                continue
            for z in (False, True):
                cells = [num(link_bytes(totals[f][0], totals[f][1], scale, link, zstd=z)) for f in bformats]
                if any(c != "-" for c in cells):
                    rows.append([f"{link}: {label}" + (", zstd-3" if z else "")] + cells)
            if link in NATIVE_BYTES:
                for z in (False, True):
                    v = link_bytes(xb_bytes, ncyc, scale, link, native=True, zstd=z)
                    rows.append([f"{link}: XBuffer byte-level delta" + (", zstd-3" if z else ""), num(v)] + [""] * (len(bformats) - 1))
        print(table(["link"] + bformats, rows))

    # 6. character benchmark
    for p in sorted((x86 / "character-ir").glob("seed*.json")) if (x86 / "character-ir").exists() else []:
        data = json.loads(p.read_text())
        print(f"## Character benchmark, instructions per operation ({p.name})\n")
        print("`bench/cppcon2024/complexity_bench.cpp`; `wire_*` columns are bytes. `trusted_reuse` and `checked_reuse` "
              "are one send and receive, `hop_trusted` receives, edits and sends on, `rw_rich` is one iteration of the "
              "edit loop on a held object.\n")
        metrics = ["wire_raw", "wire_zstd3", "trusted_reuse", "checked_reuse", "hop_trusted", "rw_rich"]
        for workload, libs in data.items():
            rows = [[lib] + [num(m.get(k)) for k in metrics] for lib, m in libs.items()]
            print(f"### {workload}\n")
            print(table(["library"] + metrics, rows))


if __name__ == "__main__":
    main()
