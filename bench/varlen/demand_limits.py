"""Exercise small versions of both cache budgets under MSVC ASan."""
import shutil
import subprocess
import sys
from pathlib import Path

if __name__ != "__main__" or len(sys.argv) != 2 or not __debug__:
    sys.exit("usage: python demand_limits.py NEW_DIRECTORY")
here = Path(__file__).resolve().parent
out = Path(sys.argv[1]).resolve()
out.mkdir()
for header in here.parent.parent.glob("xbuffer*.hpp"):
    shutil.copyfile(header, out / header.name)
vm = out / "xbuffer_virtual_memory.hpp"
text = vm.read_text(encoding="utf8")
allocation = "::HeapAlloc(::GetProcessHeap(), 0, sizeof(Batch))"
for old, new in [
    ("sizeof(void*) == 8 ? 2048 : 0", "sizeof(void*) == 8 ? 32 : 0"),
    ("::GlobalMemoryStatusEx(&m)", "::sample_memory(&m)"),
    (allocation, "(::pressure == ::Pressure::Descriptor ? nullptr : " + allocation + ")"),
]:
    assert text.count(old) == 1
    text = text.replace(old, new)
vm.write_text(text, encoding="utf8")
for mode, flags in [("on", ["/EHsc"]), ("off", ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"])]:
    exe = out / (mode + ".exe")
    subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/permissive-", "/Zc:preprocessor",
                    "/bigobj", "/O1", "/MT", "/Zi", "/fsanitize=address", *flags, "/I" + str(out),
                    "/Fo:" + mode + ".obj", "/Fe:" + exe.name, here / "demand_limits.cpp"],
                   cwd=out, check=True)
    data = subprocess.check_output([exe], cwd=out, text=True, timeout=180)
    assert data.splitlines() == (["refusal,0,2049"] + [f"refusal,{i},1025" for i in range(1, 6)]
                                 + ["workers,8,2056"] * 5 + ["handoff,2,2048"])
    (out / ("demand_" + mode + ".csv")).write_text("case,parameter,owners\n" + data, newline="\n")
    print(mode, "twelve cache budget and transfer checks passed", flush=True)
