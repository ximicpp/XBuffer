#!/usr/bin/env python3
"""What the prototype costs besides time, beside 2.x and the library: cost.py BASE. BASE is a checkout of 2.x (afee66e2).

Prints the memory of a process per object, the code and the compile time of one more message type (that of bench/core/cost.py),
the sizes of packed characters before and after zstd -3, and the lines of code.
"""
import pathlib
import re
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
CORE = ROOT / "bench" / "core"
BASE = pathlib.Path(sys.argv[1]).resolve()
OUT = pathlib.Path("/tmp/explore-offsets-cost")
OUT.mkdir(exist_ok=True)
sys.path.insert(0, str(CORE))
import cost as core_cost  # noqa: E402

TYPE = """
namespace t{n} {{
struct Item {{ std::uint32_t id, count; off::Text name; off::List<std::uint32_t> flags; }};
struct Hero {{ std::uint32_t id; std::int32_t hp; off::Text name; off::List<Item> bag; }};
struct Unit {{
    std::uint64_t id;
    {extra}
    off::Text name;
    off::List<Hero> heroes;
    off::Map<std::uint32_t, Item> items;
}};
}}
OFF_RECORD(t{n}::Item, id, count, name, flags)
OFF_RECORD(t{n}::Hero, id, hp, name, bag)
OFF_RECORD(t{n}::Unit, id, {names}, name, heroes, items)
namespace t{n} {{
using Object = off::Message<Unit>;
void change(Object& m, std::uint32_t k, const char* text) {{
    m->id += k;
    m[m->name] = text;
    Hero& hero = m[m->heroes].emplace_back();
    hero.id = k;
    m[hero.name] = text;
    Item& item = m[m->items][k];
    item.count += 1;
    m[item.name] = text;
    m[item.flags].push_back(k);
    m[m->items].erase(k + 1);
    if (m[m->heroes].size() > 8) m[m->heroes].pop_back();
}}
std::uint64_t look(const Object& m) {{
    std::uint64_t sum = 0;
    for (const Hero& hero : m[m->heroes]) sum += static_cast<std::uint32_t>(hero.hp) + m[hero.name].size();
    return sum;
}}
void send(Object& m, std::string& out) {{ out.assign(m.bytes()); }}
bool pack(Object& m, std::string& out) {{ return m.pack(out); }}
bool load(Object& m, const std::string& message) {{ return m.load<off::From::our_servers>(message) == off::Result::ok; }}
bool load_checked(Object& m, const std::string& message) {{ return m.load<off::From::anyone>(message) == off::Result::ok; }}
}}
"""


def run(*command, **options):
    return subprocess.run([str(c) for c in command], check=True, capture_output=True, text=True, **options).stdout


def flags(subject):
    name, tree = ("2x", BASE) if subject == "2.x" else ("new", ROOT / "include")
    return ["-std=c++20", "-DNDEBUG", f'-DBENCH_SUBJECT="subject_{name}.hpp"', f"-I{tree}", f"-I{CORE}"]


def code_of(compiler, subject):
    measured = []
    for count in (1, 6):
        source = OUT / f"types-{subject}-{count}.cpp"
        text = '#define BENCH_OWN_MAIN 1\n#include "frame.hpp"\n' + (f'#include "{HERE}/message.hpp"\n' if subject == "offsets" else "")
        for n in range(count):
            names = [f"p{n}_{k}" for k in range(2 * (n % 3) + 2)]
            text += (TYPE if subject == "offsets" else core_cost.TYPE).format(
                n=n, extra=f"std::uint32_t {', '.join(names)};", names=", ".join(names))
        source.write_text(text)
        file, seconds = source.with_suffix(f".{compiler}.o"), []
        for _ in range(3):
            start = time.monotonic()
            run(compiler, *flags(subject), "-O2", "-c", source, "-o", file)
            seconds.append(time.monotonic() - start)
        sections = re.findall(r"^(\.\S+)\s+(\d+)", run("size", "-A", file), re.MULTILINE)
        measured.append((sum(int(s) for name, s in sections if name.startswith(".text")) / 1024,
                         sum(int(s) for name, s in sections if name.startswith((".rodata", ".data", ".gcc_except_table", ".eh_frame"))) / 1024,
                         min(seconds)))
    return [(six - one) / 5 for one, six in zip(*measured)]


print("one more message type, -O2       KB code   KB other    seconds")
for compiler in ("g++", "clang++"):
    for subject in ("2.x", "library", "offsets"):
        print(f"{compiler + ' ' + subject:28}" + "".join(f"{x:11.2f}" for x in code_of(compiler, subject)))

print("\nbytes per object             in the process      image     packed")
for subject in ("2.x", "library", "offsets"):
    file = OUT / f"memory-{subject}"
    run("g++", *flags(subject), "-O3", (HERE / "bench" if subject == "offsets" else CORE) / "memory.cpp", "-o", file)
    for scenario in ("grow", "edits"):
        for line in run(file, scenario).splitlines():
            name, process, *rest = line.split()
            print(f"{subject + ' ' + name:28}{process:>15}{rest[-2]:>11}{rest[-1]:>11}")

print("\nlines of code: " + ", ".join(
    f"{name} {sum(len(f.read_text().splitlines()) for f in files)}" for name, files in {
        "library core": (ROOT / "include" / "xbuffer").glob("*.hpp"), "offsets": HERE.glob("*.hpp")}.items()))
