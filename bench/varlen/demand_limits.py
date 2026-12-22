"""Exercise small versions of both cache budgets under MSVC ASan."""
import shutil
import subprocess
import sys
from pathlib import Path

if __name__ != "__main__" or len(sys.argv) < 2 or sys.argv[2:] not in ([], ["--page"]) or not __debug__:
    sys.exit("usage: python demand_limits.py NEW_DIRECTORY [--page]")
page = len(sys.argv) == 3
here = Path(__file__).resolve().parent
out = Path(sys.argv[1]).resolve()
out.mkdir()
for header in here.parent.parent.glob("xbuffer*.hpp"):
    shutil.copyfile(header, out / header.name)
vm = out / "xbuffer_virtual_memory.hpp"
text = vm.read_text(encoding="utf8")
allocation = "::HeapAlloc(::GetProcessHeap(), 0, sizeof(Batch))"
for old, new in [
    ("sizeof(void*) == 8 ? 2048 : 0", f"sizeof(void*) == 8 ? {64 if page else 32} : 0"),
    ("::GlobalMemoryStatusEx(&m)", "::sample_memory(&m)"),
    (allocation, "(::pressure == ::Pressure::Descriptor ? nullptr : " + allocation + ")"),
]:
    assert text.count(old) == 1
    text = text.replace(old, new)
vm.write_text(text, encoding="utf8")
for mode, flags in [("on", ["/EHsc"]), ("off", ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"])]:
    exe = out / (mode + ".exe")
    if page:
        flags.append("/DTEST_PAGE")
    subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/permissive-", "/Zc:preprocessor",
                    "/bigobj", "/O1", "/MT", "/Zi", "/fsanitize=address", *flags, "/I" + str(out),
                    "/Fo:" + mode + ".obj", "/Fe:" + exe.name, here / "demand_limits.cpp"],
                   cwd=out, check=True)
    data = subprocess.check_output([exe], cwd=out, text=True, timeout=180)
    base = 2048 if page else 1024
    lines = data.splitlines()
    for i in range(6):
        key, kind, n = lines[i].split(",")
        cap = 1 + base * (1 if i else 2)
        assert (key, int(kind)) == ("refusal", i) and cap - (15 if page else 0) <= int(n) <= cap
    assert lines[6:] == [f"workers,8,{2 * base + 8}"] * 5 + [f"handoff,2,{2 * base}"]
    prefix = "demand_page_" if page else "demand_"
    (out / (prefix + mode + ".csv")).write_text("case,parameter,owners\n" + data, newline="\n")
    print(mode, "twelve cache budget and transfer checks passed", flush=True)
