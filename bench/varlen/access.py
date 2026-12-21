"""Check scope use and confirm violations fail for the intended reason."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[2]
source = Path(__file__).with_name("default_access.cpp")
flags = ["/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-", "/bigobj",
         "/O2", "/MT", "/DNDEBUG", "/I" + str(root)]


def verify(job):
    mode, case = job
    name = mode + "_" + case
    args = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
    if case != "ok":
        args += ["/c", "/D" + case]
    result = subprocess.run(["cl", *flags, *args, "/Fo:" + name + ".obj", "/Fe:" + name + ".exe",
                             source], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=out)
    (out / (name + ".log")).write_bytes(result.stdout)
    if case == "ok":
        result.check_returncode()
        subprocess.run([out / (name + ".exe")], cwd=out, check=True)
    else:
        expected = b"edit(f): f must return void" if case == "EDIT_RESULT" else (
            b"C3490" if case == "READ_MUTATE" else b"read(f): f may not return")
        assert result.returncode != 0 and expected in result.stdout, name
    print(name, "passed", flush=True)


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 2:
        sys.exit("usage: python access.py NEW_DIRECTORY")
    out = Path(sys.argv[1]).resolve()
    out.mkdir()
    cases = "ok RETURN_POINTER RETURN_REFERENCE RETURN_VIEW RETURN_SPAN EDIT_RESULT READ_MUTATE".split()
    with ThreadPoolExecutor(6) as pool:
        list(pool.map(verify, [(m, c) for m in ("on", "off") for c in cases]))
