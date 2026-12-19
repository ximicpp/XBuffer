"""Generate Windows-only counting headers in a new directory, never time them."""

from pathlib import Path
import sys


root = Path(__file__).resolve().parents[2]
out = Path(sys.argv[1])
out.mkdir()
for src in root.glob("xbuffer*.hpp"):
    (out / src.name).write_bytes(src.read_bytes())


def patch(file, needle, replacement):
    path = out / ("xbuffer_" + file + ".hpp")
    text = path.read_text(encoding="utf8")
    if text.count(needle) != 1:
        raise ValueError(f"{path.name}: expected one {needle!r}")
    path.write_bytes(text.replace(needle, replacement).encode("utf8"))


def before(file, needle, addition):
    patch(file, needle, addition + "\n            " + needle)


before("virtual_memory", "mapped_bytes_ = span;",
       "++::counts.commits; ::counts.commit_bytes += accessible_bytes_ + host_header;")
before("virtual_memory", "accessible_bytes_ = new_accessible_bytes;",
       "++::counts.commits; ::counts.commit_bytes += extra;")
before("virtual_memory", "logical_bytes_ = new_logical_bytes;\n        if (zero_from_",
       "++::counts.logical; ::counts.cleared += dirty_end - logical_bytes_;")
patch("slot_storage", "return static_cast<char*>(chunk);",
      "{ ++::counts.commits; ::counts.commit_bytes += bytes; return static_cast<char*>(chunk); }")
before("arena", "buffer_.swap(next);\n            settle_stay_bound();",
       "++::counts.moves; if (copy) ::counts.whole_bytes += used_end_clamped();")
before("arena", "if (!buffer_.overwrite_in_place(image, size)) return false;",
       "++::counts.layouts;")
