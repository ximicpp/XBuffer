"""Check the actual in-capacity push loop in MSVC x64 link maps and images."""
import argparse
import csv
import hashlib
from pathlib import Path
import re
import subprocess
import sys


def inspect(exe, suite, *, stack=False):
    """Follow fall-through on guard success and skip any out-of-line block."""
    link = exe.with_suffix(".exe.map")
    if not link.exists():
        link = exe.with_suffix(".map")
    text = link.read_text(errors="replace")
    base = int(re.search(r"Preferred load address is ([0-9a-fA-F]+)", text)[1], 16)
    symbol = {"varlen": r"\?vector_case@@YA_KHH_N@Z",
              "integers": r"\?fill@@\S+",
              "stable": r"\?\?\$fill@\$0A\S+"}[suite]
    start = int(re.search(r"\s" + symbol + r"\s+([0-9a-fA-F]+) f", text)[1], 16)
    end = start + (1500 if suite == "varlen" else 3500)
    dump = subprocess.check_output(["llvm-objdump", "-d", "--x86-asm-syntax=intel",
                                    "--start-address=" + hex(start), "--stop-address=" + hex(end), exe], text=True)
    code = {}
    for line in dump.splitlines():
        m = re.match(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*([a-z0-9]+)\s*(.*)", line)
        if m:
            code[int(m[1], 16)] = bytes.fromhex(m[2]), m[3], m[4].split(" <")[0]
    loops = []
    for back, (raw, op, operand) in code.items():
        if op != "jb" or not operand.startswith("0x"):
            continue
        entry = int(operand, 16)
        if entry not in code or entry >= back:
            continue
        pc = entry
        path = []
        while pc in code and pc <= back:
            data, name, arg = code[pc]
            path.append((data, name, arg))
            if name == "jmp" and arg.startswith("0x") and pc < int(arg, 16) <= back:
                pc = int(arg, 16)
            else:
                pc += len(data)
        ops = [r[1] for r in path]
        if "movsxd" not in ops or "jae" not in ops or ops[-1] != "jb" or "call" in ops:
            continue
        if not any(name == "cmp" and "qword ptr" in arg for _, name, arg in path):
            continue
        if not any(name == "mov" and "4*" in arg and arg.startswith("dword ptr") for _, name, arg in path):
            continue
        hit = b"".join(r[0] for r in path)
        stop = back + len(raw)
        result = [hex(entry - base), entry % 64, hex(back - base), back % 64,
                  stop - entry, len(hit), len(ops), ops.count("jmp"), hashlib.sha256(hit).hexdigest()]
        if stack:
            result.append(sum("[rsp" in arg or "[rbp " in arg for _, _, arg in path))
        loops.append(result)
    if len(loops) != 1:
        raise ValueError(f"{exe}: found {len(loops)} push loops, inspect the disassembly manually")
    return loops[0]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--g13", action="store_true", help="G11/G12/G13 with noinline refills and stack operands")
    args = parser.parse_args()
    writer = csv.writer(sys.stdout, lineterminator="\n")
    columns = ("suite revision mode pad entry_rva entry_mod64 back_rva back_mod64 span_bytes "
               "hit_bytes instructions forward_jumps hit_sha256").split()
    writer.writerow(columns + (["stack_operands"] if args.g13 else []))
    suites = ("varlen", "stable", "integers") if args.g13 else ("varlen", "stable")
    revisions = ("g11", "g12", "g13") if args.g13 else ("g10", "g11", "g12")
    for suite in suites:
        for rev in revisions:
            for mode in ("off", "on"):
                group = []
                for pad in (0, 1, 16, 32):
                    result = inspect(args.build / f"{suite}_{rev}_{mode}_{pad}.exe", suite, stack=args.g13)
                    group.append(result)
                    writer.writerow([suite, rev, mode, pad, *result])
                if len({r[1] for r in group}) != 4 or len({r[8] for r in group}) != 1:
                    raise ValueError(f"{suite}/{rev}/{mode}: unexpected entry positions or different hit code")
