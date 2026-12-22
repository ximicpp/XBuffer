"""MSVC, diagnostic copies only. Compare process heap with already hot metadata."""
from pathlib import Path
import argparse
import csv
import json
import shutil
from statistics import median
import subprocess

from host_storage import MODES, HERE, digest, pin

HEAD = ("turn pos mode limit bank wave bytes setup total mean p99 alloc_count alloc_mean alloc_p99 "
        "plain_count plain_mean plain_p99").split()
OUT = "limit phase bank metric ns delta wins pairs".split()

# A probe for one thread and a fixed population. This bank lives only in
# the test program. Its setup touches all its memory before the first wave.
BANK = r"""
namespace meta_probe {
    static bool bank;
    static std::size_t size, calls, live;
    static void* spare[512];
    static unsigned char* storage;
    static void init(std::size_t width) {
        size = width;
        if (bank) {
            storage = static_cast<unsigned char*>(::HeapAlloc(::GetProcessHeap(), 0, width * 512));
            if (!storage) std::abort();
            for (unsigned i = 0; i < 512; ++i) {
                spare[i] = storage + i * width;
                *static_cast<volatile unsigned char*>(spare[i]) = 0;
            }
        }
    }
    static void* take() noexcept {
        if (live == 512) std::abort();
        ++calls;
        auto* p = bank ? spare[live] : ::HeapAlloc(::GetProcessHeap(), 0, size);
        if (!p) std::abort();
        ++live;
        return p;
    }
    static void drop(void* p) noexcept {
        if (!live) std::abort();
        if (bank) spare[--live] = p;
        else {
            --live;
            if (!::HeapFree(::GetProcessHeap(), 0, p)) std::abort();
        }
    }
    static void finish() {
        if (live || (bank && !::HeapFree(::GetProcessHeap(), 0, storage))) std::abort();
    }
}
"""
START = """
    check(!observe && n == 65536 && cycles == 3);
    meta_probe::bank = std::atoi(argv[5]) != 0;
    const auto setup = Clock::now();
    using Descriptor = detail::StableCache::Batch;
    static_assert(alignof(Descriptor) <= MEMORY_ALLOCATION_ALIGNMENT);
    meta_probe::init(sizeof(Descriptor));
    const auto setup_ns = ns(setup);
    std::vector<U> allocation(n / 64);
"""
REPORT = r"""
        check(used == Q(n) * 72 && meta_probe::live == 512);
        std::printf("probe,%u,%zu,%llu,%llu", pass, meta_probe::size, setup_ns, destroyed);
        for (int group : {-1, 1, 0}) {
            Q sum = 0;
            std::vector<Q> selected;
            for (U i = 0; i < n / 64; ++i) {
                if (group != -1 && allocation[i] != U(group)) continue;
                sum += destroy[i];
                selected.push_back(destroy[i]);
            }
            std::sort(selected.begin(), selected.end());
            auto rank = (selected.size() * 99 + 99) / 100 - 1;
            if (group != -1) std::printf(",%zu", selected.size());
            std::printf(",%.6f,%.6f", double(sum) / (selected.size() * 64), selected[rank] / 64.);
        }
        std::puts("");
"""


def replace(text, old, new):
    assert text.count(old) == 1
    return text.replace(old, new)


def prepare(out):
    out.mkdir()
    for h in HERE.parent.parent.glob("xbuffer*.hpp"):
        shutil.copyfile(h, out / h.name)
    vm = out / "xbuffer_virtual_memory.hpp"
    text = vm.read_text(encoding="utf8")
    text = replace(text, "::HeapAlloc(::GetProcessHeap(), 0, sizeof(Batch))", "::meta_probe::take()")
    text = replace(text, "::HeapFree(::GetProcessHeap(), 0, p);", "::meta_probe::drop(p);")
    vm.write_text(text, encoding="utf8")
    text = '#define NOMINMAX\n#include <windows.h>\n#include <cstdlib>\n#include <cstddef>\n' + BANK + (HERE / "mass.cpp").read_text()
    text = replace(text, "argc == 5", "argc == 6")
    text = replace(text, "    auto before = memory();", START + "    auto before = memory();")
    text = replace(text, "            for (U i = batch; i < batch + 64; ++i) std::destroy_at(data + i);",
                   "            const auto before_calls = meta_probe::calls;\n"
                   "            for (U i = batch; i < batch + 64; ++i) std::destroy_at(data + i);")
    text = replace(text, "            destroy[batch / 64] = ns(t0);",
                   "            destroy[batch / 64] = ns(t0);\n"
                   "            allocation[batch / 64] = U(meta_probe::calls - before_calls);")
    text = replace(text, "        std::sort(create.begin(), create.end());", REPORT)
    text = replace(text, "    alloc.deallocate(data, n);", "    meta_probe::finish();\n    alloc.deallocate(data, n);")
    (out / "probe.cpp").write_text(text, encoding="utf8")
    hashes = {}
    for mode in MODES:
        flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
        exe = mode + ".exe"
        subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/permissive-", "/Zc:preprocessor",
                        "/bigobj", "/O2", "/MT", "/DNDEBUG", "/DDENSITY_STABLE", *flags, "/Fe:" + exe,
                        "probe.cpp"], cwd=out, check=True)
        hashes[exe] = digest(out / exe)
    (out / "manifest.json").write_text(json.dumps(hashes))


def plan():
    for turn in range(6):
        for mode in MODES if turn % 2 else MODES[::-1]:
            for cap in (0, 960):
                order = (0, 1) if (turn + (mode == "on")) % 2 else (1, 0)
                for pos, bank in enumerate(order):
                    yield turn, pos, mode, cap, bank


def run(build, out):
    pin(6)
    out.mkdir()
    for name, sha in json.loads((build / "manifest.json").read_text()).items():
        assert digest(build / name) == sha
    with (out / "descriptors.csv").open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(HEAD)
        for key in plan():
            turn, pos, mode, cap, bank = key
            lines = subprocess.check_output([build / (mode + ".exe"), "65536", str(cap), "3", "0", str(bank)],
                                            text=True, timeout=60)
            for line in csv.reader(lines.splitlines()):
                if line[0] == "probe":
                    w.writerow([*key, *line[1:]])
            if not pos:
                f.flush()


def check(out, save=False):
    data = {}
    with (out / "descriptors.csv").open(newline="") as f:
        rows = csv.reader(f)
        assert next(rows) == HEAD
        for key in plan():
            for wave in range(3):
                row = next(rows)
                assert row[:6] == [*map(str, key), str(wave)]
                r = dict(zip(HEAD, row, strict=True))
                a, b = int(r["alloc_count"]), int(r["plain_count"])
                assert a == (511 if wave else 512) and a + b == 1024
                diff = float(r["mean"]) - (a * float(r["alloc_mean"]) + b * float(r["plain_mean"])) / 1024
                assert abs(diff) < 0.000002 and float(r["total"]) / 65536 >= float(r["mean"]) - 0.001
                turn, pos, mode, cap, bank = key
                data[cap, bank, wave, turn, mode] = r
        assert next(rows, None) is None
    summary = []
    for cap in (0, 960):
        for phase, waves in (("cold", (0,)), ("warm", (1, 2))):
            for bank in (0, 1):
                for k in ("total", "p99", "alloc_mean", "alloc_p99", "plain_mean", "plain_p99"):
                    def series(b):
                        return [median(float(data[cap, b, w, t, m][k]) for w in waves) / (65536 if k == "total" else 1)
                                for t in range(6) for m in MODES]
                    curr = series(bank)
                    delta = [100 * (v / ref - 1) for v, ref in zip(curr, series(0), strict=True)]
                    summary.append([cap, phase, bank, k, round(median(curr), 3), round(median(delta), 3),
                                    sum(d < 0 for d in delta), len(curr)])
    file = out / "descriptor_summary.csv"
    if save:
        with file.open("x", newline="") as f:
            w = csv.writer(f, lineterminator="\n")
            w.writerow(OUT)
            w.writerows(summary)
    with file.open(newline="") as f:
        assert list(csv.reader(f)) == [OUT, *[list(map(str, row)) for row in summary]]
    print("48 diagnostic processes and 147456 destruction batches checked")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--prepare", action="store_true")
    group.add_argument("--measure", type=Path)
    group.add_argument("--check", action="store_true")
    a = parser.parse_args()
    if not __debug__:
        parser.error("enable assertions")
    if a.prepare:
        prepare(a.directory)
    elif a.measure:
        run(a.directory, a.measure)
        check(a.measure, save=True)
    else:
        check(a.directory)
