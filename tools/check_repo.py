#!/usr/bin/env python3
"""Rules about the repository's text that no compiler checks.

usage: check_repo.py      (the `meta` step of tools/local_validate.sh)

- Tracked text files are English: no Chinese, Japanese or Korean characters,
  which compilers and terminals with another code page garble. Test data that
  needs such bytes writes them as escapes.
- Of the headers in the repository root, contrib/ and experimental/ only
  xbuffer_schema_reflect.hpp uses reflection (std::meta, ^^), so the field-list
  builds see the same code.
- The examples stay on the public interface: they never name XUntypedBuffer or
  XBufferCore and never call raw().
- csharp/XBuffer/Native.cs names the version in XBUFFER_VERSION (test_version checks
  xbuffer_version.hpp).
- Every relative link of a Markdown file leads to a tracked file or directory,
  and to a heading that is there.
"""
import posixpath
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CJK = re.compile("[\u2e80-\u2fdf\u3000-\u9fff\ua960-\ua97f\uac00-\ud7ff\uf900-\ufaff\ufe30-\ufe4f\uff00-\uffef"
                 "\U00020000-\U0003ffff]")
REFLECTION = re.compile(r"std::meta|\^\^")
LOW_LEVEL = re.compile(r"\bXUntypedBuffer\b|\bXBufferCore\b|(?:\.|->)\s*raw\s*\(\s*\)")
LINK = re.compile(r"\]\(([^)\s]+)\)|^\[[^\]]+\]:\s+(\S+)", re.M)


def tracked():
    """Path and text of every tracked file; None for a submodule or a binary file."""
    listing = subprocess.run(["git", "-C", str(ROOT), "ls-files", "-z"], capture_output=True, check=True).stdout
    for name in filter(None, listing.decode().split("\0")):
        path = ROOT / name
        data = path.read_bytes() if path.is_file() else None
        yield name, None if data is None or b"\0" in data[:8192] else data.decode("utf-8", "replace")


def code_lines(text):
    """The lines of a C++ file without comments and string literals."""
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    return [re.sub(r'"(?:\\.|[^"\\])*"', '""', line).split("//", 1)[0] for line in text.split("\n")]


def anchors(text):
    """The names GitHub gives to the headings of a Markdown file."""
    names = {}
    for heading in re.findall(r"^#+ +(.*?) *$", re.sub(r"```.*?```", "", text, flags=re.S), re.M):
        heading = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", heading).lower()
        name = re.sub(r"[^\w\- ]", "", heading).replace(" ", "-")
        names[name] = names.get(name, -1) + 1
        yield f"{name}-{names[name]}" if names[name] else name


def main():
    files = dict(tracked())
    known = set(files)
    for name in files:
        while name := posixpath.dirname(name):
            known.add(name)
    problems = []

    def report(name, lines, pattern, message):
        problems.extend(f"{name}:{n}: {message}: {line.strip()[:120]}"
                        for n, line in enumerate(lines, 1) if pattern.search(line))

    for name, text in files.items():
        if text is None:
            continue
        report(name, text.split("\n"), CJK, "not English")
        if (name.endswith(".hpp") and name.partition("/")[0] in (name, "contrib", "experimental") and
                name != "xbuffer_schema_reflect.hpp"):
            report(name, code_lines(text), REFLECTION, "reflection outside xbuffer_schema_reflect.hpp")
        if name.startswith("examples/") and name.endswith((".cpp", ".hpp")):
            report(name, text.split("\n"), LOW_LEVEL, "an example below the public interface")
        if name.endswith(".md"):
            for link in LINK.finditer(re.sub(r"```.*?```", "", text, flags=re.S)):
                target, _, anchor = (link[1] or link[2]).partition("#")
                if re.match(r"[a-z]+:", target):
                    continue
                target = posixpath.normpath(posixpath.join(posixpath.dirname(name), target)) if target else name
                if target not in known and target != ".":
                    problems.append(f"{name}: no {target}")
                elif anchor and target.endswith(".md") and anchor not in anchors(files[target]):
                    problems.append(f"{name}: no #{anchor} in {target}")

    major, minor, patch = files["XBUFFER_VERSION"].strip().split("-")[0].split(".")
    expected = f"Version = {major} << 16 | {minor} << 8 | {patch};"
    if expected not in files["csharp/XBuffer/Native.cs"]:
        problems.append(f"csharp/XBuffer/Native.cs: expected {expected}")

    print(*problems, f"check_repo: {len(problems)} problems in {len(files)} tracked files", sep="\n")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
