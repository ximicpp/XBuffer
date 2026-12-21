"""Match both revisions at the same logical size and maximum, varying storage only."""
import csv
from pathlib import Path
import subprocess
import sys

from mass import COLUMNS, HERE, MODES, pin

if __name__ != "__main__" or len(sys.argv) != 4 or not __debug__:
    sys.exit("usage: python fixed_cost.py NEW_DIRECTORY G14 G16")
out = Path(sys.argv[1]).resolve()
out.mkdir()
source = (HERE / "mass.cpp").read_text()
start = source.index("static B make_owner(")
end = source.index("static Q ns(", start)
driver = source[:start] + """
static B make_owner(U) {
#ifdef LEGACY
    return B::create(4032, maximum_capacity(4194240).with_growth(XGrowPolicy::Explicit));
#else
    return B::create(4032, stable(4194240));
#endif
}
""" + source[end:]
probe = "MEMORY_BASIC_INFORMATION region{};"
assert driver.count(probe) == 1
driver = driver.replace(probe, """
                check(b.get_size() == 4032 && b.maximum_capacity() == 4194240);
#ifdef LEGACY
                check(b.raw().storage_kind() == XStorageKind::MovableSlot);
#else
                check(b.raw().storage_kind() == XStorageKind::Vm && b.address_stable());
#endif
                """ + probe)
(out / "cost.cpp").write_text(driver)
tags = ["g14_slot", "g14_stable", "g16_slot", "g16_stable"]
for mode in MODES:
    for tag in tags:
        root = Path(sys.argv[2 if tag.startswith("g14") else 3]).resolve()
        name = tag + "_" + mode
        extra = ["/DLEGACY"] if tag.endswith("slot") else []
        flags = ["/EHsc"] if mode == "on" else ["/EHs-c-", "/D_HAS_EXCEPTIONS=0", "/DXBUFFER_NO_EXCEPTIONS=1"]
        subprocess.run(["cl", "/nologo", "/std:c++20", "/utf-8", "/Zc:preprocessor", "/permissive-",
                        "/bigobj", "/O2", "/MT", "/DNDEBUG", "/DDENSITY_STABLE", *flags, *extra,
                        "/I" + str(root), "/Fo:" + name + ".obj", "/Fe:" + name + ".exe", "cost.cpp"],
                       cwd=out, check=True)

pin(6)
with (out / "fixed_cost.csv").open("w", newline="") as f:
    writer = csv.writer(f, lineterminator="\n")
    writer.writerow(("turn position mode tag cycle create_ns destroy_ns pair_ns full_ns "
                     "mapped committed resident private_including_lookup").split())
    for turn in range(9):
        observe = turn == 0
        order = tags[turn % 4:] + tags[:turn % 4]
        for mode in (MODES if turn % 2 else MODES[::-1]):
            for pos, tag in enumerate(order if turn <= 4 else order[::-1]):
                exe = out / (tag + "_" + mode + ".exe")
                result = subprocess.check_output([exe, "65536", "0", "3", str(int(observe))], text=True)
                rows = list(csv.reader(result.splitlines()))
                assert rows[0][0] == "start" and int(rows[0][-1]) == (mode == "off")
                lookup = int(rows[0][2])
                for cycle in ("0", "1", "2"):
                    def read(kind):
                        row, = [r for r in rows if r[:2] == [kind, cycle] and (kind != "mem" or r[2] == "live")]
                        return row
                    used = read("time")
                    assert int(used[-1]) == 65536 * 72
                    a, b = map(float, used[2:4])
                    if observe:
                        mem = dict(zip(COLUMNS["mem"].split(), read("mem")[1:], strict=True))
                        assert int(mem["logical"]) == 65536 * 4032
                        values = [None] * 4 + [mem["mapped"], mem["committed"], mem["resident"],
                                              int(mem["private_delta"]) + lookup]
                    else:
                        values = [a, b, round(a + b, 4), read("work")[3]] + [None] * 4
                    writer.writerow([turn, pos, mode, tag, cycle, *values])
        f.flush()
        print(turn, flush=True)
