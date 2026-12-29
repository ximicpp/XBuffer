#!/usr/bin/env python3
"""Compares the machine code of object files, function by function.

  same_code.py OBJDUMP CORE.o... WITH_EXTENSIONS.o...     as many of the one kind as of the other

tests/api/CMakeLists.txt builds the same programs twice, the second time with the headers of all extensions in front.
Every function has to consist of the same instructions. Where it stands is not compared: GCC puts functions in another
order when it has seen more of them.
"""
import collections
import re
import subprocess
import sys

FUNCTION = re.compile(r"^[0-9a-f]+ <(.+)>:$")
LINE = re.compile(r"^\s*[0-9a-f]+:\s*(.*)$")
TARGET = re.compile(r"\b[0-9a-f]+ (<.+>)")              # an address, and what objdump finds there
DISTANCE = re.compile(r"-?0x[0-9a-f]+\(%rip\)")         # the same as a distance
SECTION = re.compile(r"\s\.\S+$")                      # a place in the data, or in the cold part of a function
FILL = re.compile(r"^(data16|cs |xchg\s+%ax,%ax|nop|int3|udf)")
ALIGN = re.compile(r"^((data16|cs) )*(nop|xchg\s+%ax,%ax)")   # in front of a loop: how long depends on where the function stands
# GCC numbers the variants of a function, and calls the start of the program after the first function in the file.
NAME = [(re.compile(r"\.(constprop|isra|part|lto_priv)\.\d+"), r".\1"), (re.compile(r"_GLOBAL__sub_I_[^<>+]*"), "_GLOBAL__sub_I")]


def plain(text):
    for pattern, replacement in NAME:
        text = pattern.sub(replacement, text)
    return text


def functions(objdump, path):
    """The code of each name; a name that stands twice, such as that of a lambda's function, has both."""
    text = subprocess.run([objdump, "-dr", "--no-show-raw-insn", path], check=True, capture_output=True, text=True).stdout
    result = collections.defaultdict(list)
    code = []
    for line in text.splitlines():
        if match := FUNCTION.match(line):
            code = []
            result[plain(match[1])].append(code)
        elif (match := LINE.match(line)) and not ALIGN.match(match[1]):
            if match[1].startswith("R_"):  # the linker writes the target into the instruction before
                code[-1] = re.sub(r"<.*", "", code[-1])
                code.append(plain(SECTION.sub(" data", match[1])))
            else:
                code.append(plain(DISTANCE.sub("(%rip)", TARGET.sub(r"\1", match[1]))))
    for codes in result.values():
        for code in codes:
            while code and FILL.match(code[-1]):  # up to where the next function starts
                code.pop()
        codes.sort()
    return result


def compare(objdump, core_path, extended_path):
    core = functions(objdump, core_path)
    extended = functions(objdump, extended_path)
    different = [name for name in core | extended if core.get(name) != extended.get(name)]
    print(f"{core_path}: {len(core)} functions, {len(different)} different")
    for name in different[:20]:
        print("  " + name)
    return bool(core) and not different


def main():
    objdump, *paths = sys.argv[1:]
    half = len(paths) // 2
    if half == 0 or len(paths) != 2 * half:
        sys.exit(__doc__)
    same = [compare(objdump, *pair) for pair in zip(paths[:half], paths[half:])]
    sys.exit(not all(same))


if __name__ == "__main__":
    main()
