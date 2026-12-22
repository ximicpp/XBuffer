"""MSVC x64 ASan. Exercise a refused descriptor in a disposable header copy."""
from pathlib import Path
import shutil
import subprocess
import sys

if __name__ != "__main__" or len(sys.argv) != 2 or not __debug__:
    sys.exit("usage: python batch_failure.py NEW_DIRECTORY")
out = Path(sys.argv[1]).resolve()
out.mkdir()
here = Path(__file__).resolve().parent
for header in here.parent.parent.glob("xbuffer*.hpp"):
    shutil.copyfile(header, out / header.name)
vm = out / "xbuffer_virtual_memory.hpp"
text = vm.read_text(encoding="utf8")
call = "::HeapAlloc(::GetProcessHeap(), 0, sizeof(Batch))"
assert text.count(call) == 1
replacement = "(++::attempts, ::refuse_descriptor ? nullptr : " + call + ")"
vm.write_text(text.replace(call, replacement), encoding="utf8")

for mode, flags in [("on", ["/EHsc"]), ("off", ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"])]:
    exe = out / (mode + ".exe")
    subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/permissive-", "/Zc:preprocessor",
                    "/bigobj", "/O1", "/MT", "/Zi", "/fsanitize=address", *flags, "/I" + str(out),
                    "/Fo:" + mode + ".obj", "/Fe:" + exe.name, here / "batch_failure.cpp"],
                   cwd=out, check=True)
    data = subprocess.check_output([exe], cwd=out, text=True)
    assert data.splitlines() == [f"{limit},{n},ok" for limit in (256, 960, 4194240) for n in (2, 130, 264)]
    (out / (mode + ".csv")).write_text("limit,owners,result\n" + data, newline="\n")
    print(mode, "nine refusal and recovery scenarios verified", flush=True)
