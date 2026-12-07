#!/usr/bin/env python3
"""Tables of bench/hft/v6.sh (trading plan V6): python3 v6_summarize.py DIR.

Reads DIR/time.jsonl, DIR/clone.jsonl and DIR/ir.jsonl (whichever exist),
prints Markdown tables and writes them to DIR/tables.md. Checks that the
digests of each case agree (xo with the pool, the client with the server,
the reader with the replica, a copy with its source).
"""
import json
import os
import statistics
import sys


def load(path):
    rows = []
    if os.path.exists(path):
        with open(path) as f:
            for line in f:
                line = line.strip()
                if line.startswith("{"):
                    rows.append(json.loads(line))
    return rows


def med(v):
    return statistics.median(v) if v else None


def fmt(x, nd=0):
    if x is None:
        return "-"
    if isinstance(x, str):
        return x
    if nd == 0:
        return f"{x:,.0f}"
    return f"{x:,.{nd}f}"


def mb(x):
    return None if x is None else x / 2**20


def table(head, rows):
    out = ["| " + " | ".join(head) + " |", "|" + "|".join(" --- " for _ in head) + "|"]
    for r in rows:
        out.append("| " + " | ".join(r) + " |")
    return "\n".join(out)


def main():
    d = sys.argv[1] if len(sys.argv) > 1 else "build/hft_v6"
    time = load(os.path.join(d, "time.jsonl"))
    clone = load(os.path.join(d, "clone.jsonl"))
    ir = load(os.path.join(d, "ir.jsonl"))
    out = []
    problems = []

    def whole(r):
        return r.get("shards") == 1

    # ---- market
    uni = [r for r in time if r["case"] == "v6_universe" and not whole(r)]
    mk = [r for r in time if r["case"] == "v6_market"]
    if uni:
        rows = []
        for r in sorted(uni, key=lambda r: r["shard"]):
            rows.append([str(r["shard"]), fmt(r["underlyings"]), fmt(r["contracts"]), fmt(r["books"]), fmt(r["depth"]),
                         fmt(r["window_msgs"] / r["window_s"] / 1e6, 2), fmt(r["peak_period_msgs"]),
                         fmt(100 * r["book_msgs"] / r["window_msgs"], 1), r["stream_digest"]])
        tot = [r for r in mk if r.get("contracts")]
        out.append("### Market (8 shards)\n")
        out.append(table(["shard", "underlyings", "contracts", "books", "resting orders", "msgs/s (M)",
                          "peak msgs per 1 ms", "book msgs %", "stream digest"], rows))
        for m in tot[:1]:
            out.append(f"\nWhole market: {fmt(m['contracts'])} contracts of {fmt(m['underlyings'])} underlyings "
                       f"(largest chain {fmt(m['biggest_chain'])}), {fmt(m['books'])} order books holding "
                       f"{fmt(m['depth'])} orders after the seed; window {fmt(m['window_msgs'])} messages, "
                       f"{fmt(m['msgs_per_s'] / 1e6, 2)} M/s; the busiest underlying sends "
                       f"{100 * m['top1_share']:.1f}% of them, the 10 busiest {100 * m['top10_share']:.1f}%, "
                       f"the 100 busiest {100 * m['top100_share']:.1f}%.\n")

    # ---- replay
    def ir_of(name, phase):
        v = [r for r in ir if r["name"] == name and r["phase"] == phase]
        return v[0] if v else None

    rep = [r for r in time if r["case"] == "v6_replay"]
    if rep or ir:
        rows = []
        for s in [str(i) for i in range(8)] + ["all"]:
            sel = [r for r in rep if (whole(r) if s == "all" else (not whole(r) and str(r["shard"]) == s))]
            cells = [s if s != "all" else "whole market"]
            irs = {}
            for f in ("xo", "pool"):
                x = ir_of(f"replay.s{s}.{f}" if s != "all" else f"replay.all.{f}", "apply")
                irs[f] = x["ir"] / x["run"]["msgs"] if x else None
            cells += [fmt(irs["xo"], 1), fmt(irs["pool"], 1),
                      fmt(irs["xo"] / irs["pool"], 3) if irs["xo"] and irs["pool"] else "-"]
            ns = {f: med([r["ns_per_msg"] for r in sel if r["form"] == f]) for f in ("xo", "pool")}
            busy = {f: med([r["busy"] for r in sel if r["form"] == f]) for f in ("xo", "pool")}
            p99 = med([r["period_ns"]["p99"] for r in sel if r["form"] == "xo"])
            mx = max([r["period_ns"]["max"] for r in sel if r["form"] == "xo"], default=None)
            growths = max([r["growths"] for r in sel if r["form"] == "xo"], default=None)
            cells += [fmt(ns["xo"], 1), fmt(ns["pool"], 1), fmt(None if busy["xo"] is None else 100 * busy["xo"], 1),
                      fmt(None if p99 is None else p99 / 1e3, 0), fmt(None if mx is None else mx / 1e3, 0), fmt(growths)]
            for f in ("xo", "pool"):
                pass
            dg = {r["digest"] for r in sel}
            if len(dg) > 1:
                problems.append(f"replay shard {s}: digests differ {dg}")
            rows.append(cells)
        out.append("### Replay: the replica keeps up\n")
        out.append(table(["shard", "xo Ir/msg", "pool Ir/msg", "xo / pool", "xo ns/msg", "pool ns/msg",
                          "xo busy %", "xo period p99 us", "xo period max us", "growths"], rows))
        out.append("\nIr: cloud x86-64, callgrind, the whole window. Times: the median of the runs (on a cloud VM a "
                   "reference only). Busy: apply time over feed time on one core.\n")

    # ---- snapshot
    snap = [r for r in time if r["case"] == "v6_snapshot"]
    if snap or ir:
        rows = []
        for s in [str(i) for i in range(8)] + ["all"]:
            def pick(f):
                v = [r for r in snap if r["format"] == f and (whole(r) if s == "all" else (not whole(r) and str(r["shard"]) == s))]
                return v[0] if v else None
            x, z = pick("xo"), pick("zpp")
            def irv(f, ph):
                if s == "all":
                    return None
                v = ir_of(f"snapshot.s{s}.{f}", ph)
                return v["ir"] if v else None
            for r in (x, z):
                if r and (r["digest"] != r["client_digest"] or not r["probe_ok"]):
                    problems.append(f"snapshot shard {s} {r['format']}: client differs")
            rx, rz, oz = irv("xo", "ready"), irv("zpp", "ready"), irv("zpp", "orders")
            rows.append([s if s != "all" else "whole market",
                         fmt(mb(x and x["bytes_slack0"]), 1), fmt(mb(x and x["bytes"]), 1), fmt(mb(x and x["zstd"]), 1),
                         fmt(mb(z and z["bytes"]), 1), fmt(mb(z and z["zstd"]), 1),
                         fmt(None if rx is None else rx / 1e6, 1), fmt(None if rz is None else rz / 1e6, 1),
                         fmt(None if oz is None else oz / 1e6, 1),
                         fmt(rx / rz, 3) if rx and rz else "-", fmt(rx / (rz + oz), 3) if rx and rz and oz else "-",
                         fmt(None if not x else x["ready_p50_ns"] / 1e6, 2), fmt(None if not z else z["ready_p50_ns"] / 1e6, 2),
                         fmt(None if not z else z["orders_p50_ns"] / 1e6, 2),
                         fmt(None if not x else x["ready_cold_ns"] / 1e6, 1), fmt(None if not z else z["ready_cold_ns"] / 1e6, 1),
                         fmt(None if not x else x["snapshot_p50_ns"] / 1e6, 2), fmt(None if not z else z["snapshot_p50_ns"] / 1e6, 2)])
        out.append("### Snapshot bytes and snapshot to ready\n")
        out.append(table(["shard", "xo MiB (slack 0)", "xo MiB", "xo zstd-3", "zpp MiB", "zpp zstd-3",
                          "xo ready MIr", "zpp ready MIr", "zpp order index MIr", "xo / zpp", "xo / (zpp + order index)",
                          "xo ready ms", "zpp ready ms", "zpp order index ms", "xo cold ms", "zpp cold ms",
                          "xo snapshot ms", "zpp snapshot ms"], rows))
        out.append("\nxo: save_compact_into (default slack 1/8; slack 0 for a read-only receiver), reload (admit) "
                   "into a buffer sized and prefaulted before, then a lookup by contract id. zpp: zpp_bits into the "
                   "objects of the previous repetition, the contract index rebuilt. 'Order index': the order index "
                   "rebuilt after that, its own cost (what a receiver that applies book messages needs; xo's ready "
                   "already has it). Ready ms: warm median of 10; cold: "
                   "into fresh memory. MIr: one warm repetition.\n")

    # ---- delta
    dl = [r for r in time if r["case"] == "v6_delta"]
    if dl or ir:
        rows = []
        keys = []
        for r in dl:
            k = ("all" if whole(r) else str(r["shard"]), r["record"], r["pad_mb"], r.get("seq_touch", "msg"))
            keys.append(k)
        for k in sorted(set(keys), key=lambda k: (k[0] == "all", k[0], k[1] != "copy", k[2], k[3] != "msg")):
            s, rec, pad, seq = k
            r = [x for x in dl if ("all" if whole(x) else str(x["shard"])) == s and x["record"] == rec and x["pad_mb"] == pad
                 and x.get("seq_touch", "msg") == seq][0]
            if r["digest"] != r["reader_digest"]:
                problems.append(f"delta {k}: reader differs")
            per = r["periods"]
            name = (f"delta.s{s}" if s != "all" else "delta.all") + (f".pad{pad}" if pad else "") + \
                (".touches" if rec == "touches" else "") + (".seqperiod" if seq == "period" else "")
            def irp(ph):
                v = ir_of(name, ph)
                return v["ir"] / v["run"]["periods"] if v else None
            at, en, rd = irp("apply_touch"), irp("encode"), irp("reader")
            rp = ir_of(f"replay.s{s}.xo" if s != "all" else "replay.all.xo", "apply")
            replay_pp = rp["ir"] / rp["run"]["periods"] if rp and not pad and rec == "copy" and seq == "msg" else None
            rows.append([s if s != "all" else "whole market", rec, seq, str(pad), fmt(mb(r["buffer_bytes"]), 0),
                         fmt(r["msgs"] / per, 0), fmt(r["delta_size"]["mean"] / 1024, 1),
                         fmt(r["delta_zstd"] / per / 1024, 1), fmt(r["blocks"]["mean"], 0),
                         fmt(r["compared_bytes"]["p50"] / 1024, 0),
                         fmt(None if replay_pp is None else replay_pp / 1e3, 1),
                         fmt(None if at is None else at / 1e3, 1), fmt(None if en is None else en / 1e3, 1),
                         fmt(None if en is None else en / r["blocks"]["mean"], 0), fmt(None if rd is None else rd / 1e3, 1),
                         fmt(r["encode_ns"]["p50"] / 1e3, 1), fmt(r["encode_ns"]["p99"] / 1e3, 1),
                         fmt(mb((r["mem_key"]["rss_kb"] - r["mem_open"]["rss_kb"]) * 1024), 0)])
        out.append("### touched_only deltas to a reader, per 1 ms period\n")
        out.append(table(["shard", "baseline", "seq touched", "pad MiB", "buffer MiB", "msgs", "delta KiB", "zstd KiB", "blocks",
                          "compared KiB p50", "replay kIr", "apply+touch kIr", "encode kIr", "encode Ir/block",
                          "reader kIr", "encode us p50", "encode us p99", "baseline+log MiB"], rows))
        out.append("\nPer period means over the window. The first touched_only delta after the key compares "
                   "everything; it is written before the window and not in these rows. 'replay kIr': the same periods "
                   "without touches (case replay). 'baseline+log MiB': resident memory added by the key delta and the "
                   "first touched_only delta (the copy baseline and the touch log).\n")

    # ---- rss
    rs = [r for r in time if r["case"] == "v6_rss"]
    if rs:
        rows = []
        for r in rs:
            def dkb(a, b):
                return (r[b]["rss_kb"] - r[a]["rss_kb"]) * 1024
            rows.append(["whole market" if whole(r) else str(r["shard"]), "yes" if r["prefault"] else "no",
                         fmt(mb(r["buffer_bytes"]), 1), fmt(mb(dkb("mem_before", "mem_sized")), 1),
                         fmt(mb(dkb("mem_sized", "mem_seeded")), 1), fmt(mb(dkb("mem_seeded", "mem_ran")), 1),
                         fmt(r["window_faults"]), fmt(r["growths"]), fmt(r["prefault_ns"] / 1e6, 1),
                         fmt(None if r["mem_ran"]["pte_kb"] < 0 else (r["mem_ran"]["pte_kb"] - r["mem_before"]["pte_kb"]), 0)])
        tot = [r for r in time if r["case"] == "v6_rss_total"]
        out.append("### Resident memory\n")
        out.append(table(["shard", "prefault", "buffer MiB", "RSS + sized and prefaulted MiB", "+ seed MiB",
                          "+ window MiB", "window faults", "growths", "prefault ms", "page tables + KiB"], rows))
        for t in tot:
            out.append(f"\nTotal ({t['shards']} shard(s), prefault {'on' if t['prefault'] else 'off'}): buffers "
                       f"{fmt(mb(t['buffer_bytes']), 0)} MiB; process RSS {fmt(t['mem_start']['rss_kb'] / 1024, 0)} -> "
                       f"{fmt(t['mem_end']['rss_kb'] / 1024, 0)} MiB, peak {fmt(t['mem_end']['hwm_kb'] / 1024, 0)} MiB "
                       f"(the peak includes one shard's message stream).")
        out.append("")

    # ---- clone
    if clone:
        rows = []
        for r in clone:
            base = [x for x in clone if x["mode"] == "none" and x["state_bytes"] == r["state_bytes"]
                    and x.get("shards") == r.get("shards")]
            if r["mode"] in ("clone", "clone_into") and r["digest_at"] != r["copy_digest"]:
                problems.append(f"clone {r['mode']} {r['state_bytes']}: copy differs")
            dur = r["during_ns"] if r["during_ns"]["n"] else None
            post = r["post_ns"]
            rows.append(["whole market" if whole(r) else f"shard {r['shard']}", fmt(mb(r["state_bytes"]), 0), r["mode"],
                         fmt(r["stall_ns"] / 1e6, 2), fmt(r["stall_faults"]),
                         fmt(r["child_ns"] / 1e6, 0) if r["mode"] == "fork" else "-",
                         fmt(r["periods_during"]) if r["mode"] == "fork" else "-",
                         fmt(dur["p50"] / 1e3, 0) if dur else "-", fmt(dur["max"] / 1e3, 0) if dur else "-",
                         fmt(r["faults_during"]) if r["mode"] == "fork" else "-",
                         fmt(post["p50"] / 1e3, 0), fmt(post["p99"] / 1e3, 0),
                         fmt(base[0]["post_ns"]["p50"] / 1e3, 0) if base else "-"])
        out.append("### Snapshot stall of one buffer: copy against fork\n")
        out.append(table(["state", "buffer MiB", "mode", "stall ms", "stall faults", "child ms", "periods while child lives",
                          "period p50 us (child)", "period max us (child)", "COW faults", "period p50 us after",
                          "period p99 us after", "baseline p50 us"], rows))
        out.append("\nThe replica runs to a quarter of a 1 s window, takes the snapshot, then runs 500 more periods. "
                   "save: save_compact_into on the replica, into a new string (its pages fault; into memory written "
                   "before, the snapshot table's 'xo snapshot ms'); clone: clone(); clone_into: into a standby buffer "
                   "created and prefaulted before the open; fork: the child encodes and exits, the replica pays a "
                   "copy-on-write fault per page it writes first while the child lives. Times on a cloud VM are a reference only.\n")

    out.append("Digest checks: " + ("all agree." if not problems else "PROBLEMS: " + "; ".join(problems)))
    text = "\n".join(out)
    print(text)
    with open(os.path.join(d, "tables.md"), "w") as f:
        f.write(text + "\n")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
