#!/usr/bin/env python3
"""What the new library costs besides time, against 2.x and the limits of limits.toml.

    cost.py BASE memory     what a process takes for many objects, with glibc and with jemalloc
    cost.py BASE bytes      the sizes of the messages
    cost.py BASE code       code and compile time of one more message type, and the lines of the core
    cost.py BASE shared     two cells of small.cpp in a shared library, against the same in a program; new library only

BASE is a checkout of 2.x as for compare.py, which this script shares its programs with.
"""
import argparse
import concurrent.futures
import itertools
import pathlib
import queue
import random
import re
import statistics
import subprocess
import sys
import time

import compare

HERE, LIMITS = compare.HERE, compare.LIMITS
JEMALLOC = next((p for p in map(pathlib.Path, ("/usr/lib/x86_64-linux-gnu/libjemalloc.so.2",
                                              "/usr/lib/aarch64-linux-gnu/libjemalloc.so.2",
                                              "/usr/lib64/libjemalloc.so.2")) if p.exists()), None)

# A message type as games have them: three records, texts, lists and a map. Every way to use a buffer is instantiated.
TYPE = """
namespace t{n} {{
struct Item {{ std::uint32_t id, count; xbuffer::XString name; xbuffer::XVector<std::uint32_t> flags; }};
struct Hero {{ std::uint32_t id; std::int32_t hp; xbuffer::XString name; xbuffer::XVector<Item> bag; }};
struct Unit {{
    std::uint64_t id;
    {extra}
    xbuffer::XString name;
    xbuffer::XVector<Hero> heroes;
    xbuffer::XMap<std::uint32_t, Item> items;
}};
}}
XBUFFER_RECORD(t{n}::Item, id, count, name, flags)
XBUFFER_RECORD(t{n}::Hero, id, hp, name, bag)
XBUFFER_RECORD(t{n}::Unit, id, {names}, name, heroes, items)
BENCH_MESSAGE(t{n}::Unit, "bench.Unit{n}")
namespace t{n} {{
using Object = bench::Object<Unit>;
void change(Object& object, std::uint32_t k, const char* text) {{
    object.edit([&](Unit& u) {{
        u.id += k;
        u.name = text;
        Hero& hero = u.heroes.emplace_back();
        hero.id = k;
        hero.name = text;
        Item& item = u.items[k];
        item.count += 1;
        item.name = text;
        item.flags.push_back(k);
        u.items.erase(k + 1);
        if (u.heroes.size() > 8) u.heroes.pop_back();
    }});
}}
std::uint64_t look(const Object& object) {{
    return object.read([](const Unit& u) {{
        std::uint64_t sum = 0;
        for (const Hero& hero : u.heroes) sum += static_cast<std::uint32_t>(hero.hp) + hero.name.size();
        return sum;
    }});
}}
void send(Object& object, std::string& out) {{ object.send(out); }}
void pack(Object& object, std::string& out) {{ object.pack(out); }}
bool load(Object& object, const std::string& message) {{ return object.load(message); }}
bool load_checked(Object& object, const std::string& message) {{ return object.load_checked(message); }}
}}
"""


class Report:
    """Prints a table and counts what is over its limit."""

    def __init__(self):
        self.over = 0

    def head(self, name, *columns):
        print(f"\n{name:28}" + "".join(f"{c:>12}" for c in columns))

    def row(self, name, *values, value=None, limit=None):
        bad = limit is not None and value > limit
        self.over += bad
        print(f"{name:28}" + "".join(f"{v:>12}" for v in values) + ("  OVER" if bad else ""), flush=True)


def execute(command, **options):
    result = subprocess.run([str(c) for c in command], capture_output=True, text=True, **options)
    if result.returncode != 0:
        sys.exit(f"{' '.join(map(str, command))}\n{(result.stderr or result.stdout)[-3000:]}")
    return result.stdout


def flags_of(options, subject):
    tree = options.base if subject == "2x" else options.new / "include"
    return ["-std=c++20", "-DNDEBUG", f'-DBENCH_SUBJECT="subject_{subject}.hpp"', f"-I{tree}", f"-I{HERE}"]


def memory(options, report):
    files = {subject: options.out / f"memory-{subject}" for subject in ("2x", "new")}
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        list(pool.map(lambda s: execute([options.cxx[0], *flags_of(options, s), "-O3", HERE / "memory.cpp", "-o", files[s]]),
                      files))
    limits = LIMITS["memory"]
    for heap in (None, JEMALLOC) if JEMALLOC else (None,):
        report.head("jemalloc" if heap else "glibc", "2.x", "new", "ratio", "limit", "tables", "image", "packed")
        for scenario in ("grow", "edits"):
            environment = {"LD_PRELOAD": str(heap)} if heap else {}
            old, new = ([line.split() for line in execute([files[s], scenario], env=environment).splitlines()]
                        for s in ("2x", "new"))
            for (step, was, *_), (_, now, tables, image, packed) in zip(old, new):
                ratio = float(now) / float(was)
                report.row(step, was, now, f"{ratio:.2f}", f"{limits[scenario]:.2f}", f"{float(tables):.2%}", image, packed,
                           value=max(ratio / limits[scenario], float(tables) / limits["page_tables"]), limit=1)
    if not JEMALLOC:
        print("jemalloc is not installed")


def bytes_of(options, report):
    build = compare.Build(options, options.cxx[0], False)
    build_all([build])
    limits = LIMITS["bytes"]
    report.head("bytes", "2.x", "new", "ratio")
    sizes = {}
    for program in compare.PROGRAMS:
        old, new = (dict(line.split() for line in execute([build.files[program, s], "--sizes"]).splitlines())
                    for s in ("2x", "new"))
        for name in new:
            was, now = int(old[name]), int(new[name])
            sizes[name] = now
            allowed = was * limits["delta"] + (limits["declared_more"] if "declared" in name else 0)
            report.row(name, was, now, f"{now / was:.3f}", value=now, limit=allowed if name.startswith("delta.send") else None)
    slack = sizes["rich.hop_image"] / sizes["rich.packed"]
    report.row("rich.hop_image / rich.packed", "", f"{slack:.2f}", "", f"{limits['edited']:.2f}", value=slack,
               limit=limits["edited"])


def code_of(options, compiler, subject):
    """KB of code, KB of data and tables, seconds: what one more type adds, from files with one and with six."""
    measured = []
    for count in (1, 6):
        source = options.out / f"types-{subject}-{count}.cpp"
        source.write_text('#define BENCH_OWN_MAIN 1\n#include "frame.hpp"\n' + "".join(
            TYPE.format(n=n, extra=f"std::uint32_t {', '.join(names)};", names=", ".join(names))
            for n in range(count) for names in [[f"p{n}_{k}" for k in range(2 * (n % 3) + 2)]]))
        file = source.with_suffix(f".{pathlib.Path(compiler).name}.o")
        seconds = []
        for _ in range(2):
            start = time.monotonic()
            execute([compiler, *flags_of(options, subject), "-O2", "-c", source, "-o", file])
            seconds.append(time.monotonic() - start)
        sections = re.findall(r"^(\.\S+)\s+(\d+)", execute(["size", "-A", file]), re.MULTILINE)
        text = sum(int(size) for name, size in sections if name.startswith(".text"))
        other = sum(int(size) for name, size in sections
                    if name.startswith((".rodata", ".data", ".gcc_except_table", ".eh_frame")))
        measured.append((text / 1024, other / 1024, min(seconds)))
    return [(six - one) / 5 for one, six in zip(*measured)]


def code(options, report):
    limits = LIMITS["code"]
    report.head("one more type, -O2", "KB code", "KB other", "seconds")
    for compiler in options.cxx:
        for subject in ("2x", "new"):
            text, other, seconds = code_of(options, compiler, subject)
            report.row(f"{pathlib.Path(compiler).name} {'2.x' if subject == '2x' else 'new'}", f"{text:.1f}", f"{other:.1f}",
                       f"{seconds:.2f}", value=max(text / limits["kilobytes"], seconds / limits["seconds"]),
                       limit=1 if subject == "new" else None)
    print(f"limit: {limits['kilobytes']} KB, {limits['seconds']} seconds")
    report.head("lines", "", "limit")
    lines = {f.name: len(f.read_text().splitlines()) for f in sorted((options.new / "include" / "xbuffer").glob("*.hpp"))}
    report.row("the core", sum(lines.values()), limits["lines"], value=sum(lines.values()), limit=limits["lines"])
    longest = max(lines, key=lines.get)
    report.row(longest, lines[longest], limits["lines_of_a_file"], value=lines[longest], limit=limits["lines_of_a_file"])


def shared(options, report):
    cells = ("small.rename_long", "small.edit_push_pop")
    cores = queue.Queue()
    cores.put(1)
    for compiler in options.cxx:
        name = pathlib.Path(compiler).name
        program, library, start = (options.out / f"shared-{name}{end}" for end in ("-program", ".so", ""))
        flags = [compiler, *flags_of(options, "new"), "-O3", *compare.ALIGNED]
        execute([*flags, HERE / "small.cpp", "-o", program])
        execute([*flags, "-fPIC", "-shared", "-Dmain=run_cells", HERE / "small.cpp", "-o", library])
        main = options.out / "shared.cpp"
        main.write_text("int run_cells(int, char**);\nint main(int argc, char** argv) { return run_cells(argc, argv); }\n")
        execute([compiler, main, library, f"-Wl,-rpath,{options.out}", "-o", start])
        report.head(name, "program ns", "library ns", "ratio", "limit")
        for cell in cells:
            alone, inside = map(statistics.median, compare.time_cell(cell, (program, start), 9, cores, random.Random(cell)))
            report.row(cell, f"{alone:.1f}", f"{inside:.1f}", f"{inside / alone:.2f}", f"{LIMITS['shared']['ratio']:.2f}",
                       value=inside / alone, limit=LIMITS["shared"]["ratio"])


def build_all(builds):
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        errors = [e for e in pool.map(compare.compile_one, itertools.chain(*(b.jobs for b in builds))) if e]
    if errors:
        sys.exit("\n".join(errors))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("base", type=pathlib.Path)
    costs = {"memory": memory, "bytes": bytes_of, "code": code, "shared": shared}
    parser.add_argument("what", nargs="+", choices=costs)
    compare.add_options(parser)
    options = compare.resolved(parser.parse_args())
    report = Report()
    for what in options.what:
        costs[what](options, report)
    if report.over:
        sys.exit(f"{report.over} over their limit")


if __name__ == "__main__":
    main()
