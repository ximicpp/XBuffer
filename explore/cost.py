#!/usr/bin/env python3
"""What one more message type costs: KB of code, KB of tables, seconds of compile time, at -O2. The type and what is done with
it are those of bench/core/cost.py; for the prototypes with handles the same is written with their interface.

    cost.py BASE NEW [--cxx g++]
"""
import argparse
import pathlib
import re
import subprocess
import tempfile
import time

EXPLORE = pathlib.Path(__file__).resolve().parent
CORE = EXPLORE.parent / "bench" / "core"

HANDLES = """
namespace t{n} {{
struct Item {{ std::uint32_t id, count; mim::Text name; mim::List<std::uint32_t> flags; }};
struct Hero {{ std::uint32_t id; std::int32_t hp; mim::Text name; mim::List<Item> bag; }};
struct Unit {{ std::uint64_t id; {extra} mim::Text name; mim::List<Hero> heroes; mim::Map<std::uint32_t, Item> items; }};
}}
MIM_RECORD(t{n}::Item, name, flags)
MIM_RECORD(t{n}::Hero, name, bag)
MIM_RECORD(t{n}::Unit, name, heroes, items)
namespace t{n} {{
using Object = mim::Message<Unit>;
void change(Object& m, std::uint32_t k, const char* text) {{
    Unit& u = m.root();
    u.id += k;
    m.set(u.name, text);
    Hero& hero = m.add(u.heroes);
    hero.id = k;
    m.set(hero.name, text);
    Item& item = m.entry(u.items, k);
    item.count += 1;
    m.set(item.name, text);
    m.add(item.flags, k);
    m.erase_key(u.items, k + 1);
    if (m[u.heroes].size() > 8) m.pop(u.heroes);
}}
std::uint64_t look(const Object& m) {{
    std::uint64_t sum = 0;
    for (const Hero& hero : m[m.root().heroes]) sum += static_cast<std::uint32_t>(hero.hp) + m[hero.name].size();
    return sum;
}}
void send(Object& m, std::string& out) {{ m.send(out); }}
void pack(Object& m, std::string& out) {{ m.pack(out); }}
bool load(Object& m, const std::string& message) {{ return m.load(message); }}
bool load_checked(Object& m, const std::string& message) {{ return m.load_checked(message); }}
}}
"""

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("base", type=pathlib.Path)
parser.add_argument("new", type=pathlib.Path)
parser.add_argument("--cxx", default="g++")
options = parser.parse_args()
LIBRARY = re.search(r'^TYPE = """(.*?)^"""', (CORE / "cost.py").read_text(), re.MULTILINE | re.DOTALL).group(1)

FRAME = '#define BENCH_OWN_MAIN 1\n#include "frame.hpp"\n'
new = options.new / "include"
SUBJECTS = {
    "2.x": (FRAME, LIBRARY, [f"-I{options.base}", '-DBENCH_SUBJECT="subject_2x.hpp"']),
    "rewrite": (FRAME, LIBRARY, [f"-I{new}", '-DBENCH_SUBJECT="subject_new.hpp"']),
    "offsets": ('#include "message.hpp"\n', HANDLES, []),
    "slots": ('#include "message.hpp"\n', HANDLES, ["-DMIM_SLOTS"]),
}
with tempfile.TemporaryDirectory() as out:
    print(f"{'':10}{'KB code':>10}{'KB tables':>10}{'seconds':>10}")
    for name, (head, text, flags) in SUBJECTS.items():
        measured = []
        for count in (1, 6):
            source = pathlib.Path(out) / f"{name}-{count}.cpp"
            source.write_text(head + "".join(
                text.format(n=n, extra=f"std::uint32_t {', '.join(names)};", names=", ".join(names))
                for n in range(count) for names in [[f"p{n}_{k}" for k in range(2 * (n % 3) + 2)]]))
            file = source.with_suffix(".o")
            seconds = []
            for _ in range(2):
                start = time.monotonic()
                subprocess.run([options.cxx, "-std=c++20", "-O2", "-DNDEBUG", f"-I{CORE}", f"-I{EXPLORE / 'handles'}", *flags,
                                "-c", source, "-o", file], check=True)
                seconds.append(time.monotonic() - start)
            sections = re.findall(r"^(\.\S+)\s+(\d+)", subprocess.run(["size", "-A", file], check=True, capture_output=True,
                                                                       text=True).stdout, re.MULTILINE)
            code = sum(int(s) for n, s in sections if n.startswith(".text"))
            other = sum(int(s) for n, s in sections if n.startswith((".rodata", ".data", ".gcc_except_table", ".eh_frame")))
            measured.append((code / 1024, other / 1024, min(seconds)))
        print(f"{name:10}" + "".join(f"{(six - one) / 5:10.2f}" for one, six in zip(*measured)))
