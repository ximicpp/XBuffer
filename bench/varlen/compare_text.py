"""Hash the raw .text section of the actual PE images used for density tests."""
import csv
import hashlib
import json
from pathlib import Path
import struct
import sys

from review_stable import MODES, digest


def code(exe):
    data = exe.read_bytes()
    base, = struct.unpack_from("<I", data, 60)
    assert data[base:base + 4] == b"PE\0\0"
    count, = struct.unpack_from("<H", data, base + 6)
    skip, = struct.unpack_from("<H", data, base + 20)
    start = base + 24 + skip
    for i in range(count):
        pos = start + 40 * i
        if data[pos:pos+8].rstrip(b"\0") == b".text":
            size, off = struct.unpack_from("<II", data, pos + 16)
            assert size > 0 and off + size <= len(data)
            return size, hashlib.sha256(data[off:off + size]).hexdigest()
    raise ValueError(exe)


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) != 4:
        sys.exit("compare_text.py PRIOR_MASS CURRENT_MASS NEW_CSV")
    before, after, output = map(Path, sys.argv[1:])
    with output.open("x", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow("tag image exe_sha256 text_bytes text_sha256".split())
        for tag, root in (("prior", before), ("current", after)):
            manifest = json.loads((root / "manifest.json").read_text())
            for rev in ("g14", "g15", "g16"):
                for mode in MODES:
                    name = rev + "_" + mode
                    exe = root / (name + ".exe")
                    assert digest(exe) == manifest[name]
                    w.writerow([tag, name, manifest[name], *code(exe)])
