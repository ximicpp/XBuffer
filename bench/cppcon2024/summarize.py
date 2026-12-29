#!/usr/bin/env python3
"""Median of cppcon2024_bench runs, as Markdown tables."""
import statistics
import sys

LIBS = ("xbuffer", "zpp::bits", "MessagePack", "Protocol Buffers", "FlatBuffers", "Cap'n Proto", "cista raw", "cista offset")
STD = {"zpp::bits", "MessagePack", "FlatBuffers", "Cap'n Proto"}  # they decode into std containers
# lib with the tuned layout -> (the row of its read/write loop, what is tuned)
TUNED = {
    "xbuffer inline": ("xbuffer inline", "inline attributes, bulk calls"),
    "zpp::bits inline": ("std inline", "inline attributes, bulk calls (std containers)"),
    "cista raw inline": ("cista raw inline", "inline attributes, bulk calls"),
    "cista offset inline": ("cista offset inline", "inline attributes, bulk calls"),
}


def load(paths):
    values = {}
    for path in paths:
        with open(path, encoding="utf-8") as lines:
            for line in lines:
                if line.startswith("#") or not line.strip():
                    continue
                lib, metric, value = line.rsplit(maxsplit=2)
                values.setdefault((lib, metric), []).append(float(value))
    return {key: statistics.median(v) for key, v in values.items()}


def table(title, columns, rows):
    print(f"\n## {title}\n")
    print("| " + " | ".join(columns) + " |")
    print("| --- |" + " ---: |" * (len(columns) - 1))
    for row in rows:
        print("| " + " | ".join(cell if isinstance(cell, str) else f"{cell:,.0f}" for cell in row) + " |")


def main():
    m = load(sys.argv[1:])

    def g(lib, metric):
        return m[lib, metric]

    def against(value, base):
        return f"{value:,.0f} ({value / base:.1f}x)"

    def read_write(lib):
        return g("std (shared)" if lib in STD else lib, "rw")

    print(f"Medians of {len(sys.argv) - 1} process runs, each the median of its rounds; ns per message or iteration, bytes.")
    reuse, fresh, rw = g("xbuffer", "sr_reuse"), g("xbuffer", "sr_fresh"), g("xbuffer", "rw")
    table("Send + receive", ("Library", "reused", "new"),
          [(lib, against(g(lib, "sr_reuse"), reuse), against(g(lib, "sr_fresh"), fresh)) for lib in LIBS]
          + [("xbuffer, compact form and full check", against(g("xbuffer checked", "sr_reuse"), reuse),
              against(g("xbuffer checked", "sr_fresh"), fresh)),
             ("FlatBuffers view", against(g("FlatBuffers view", "sr_reuse"), reuse), "")])
    table("Read and write in place", ("Library", "ns"),
          [(lib + (", std containers" if lib in STD else ""), against(read_write(lib), rw)) for lib in LIBS]
          + [("xbuffer, bulk calls", against(g("xbuffer bulk", "rw"), rw)),
             ("Protocol Buffers, removed messages kept", against(g("Protocol Buffers reuse", "rw"), rw))])
    table("Size", ("Library", "raw", "zstd-3"),
          [(lib, g(lib, "bytes"), g(lib, "bytes_zstd3")) for lib in LIBS]
          + [("xbuffer, compact form", g("xbuffer checked", "bytes"), g("xbuffer checked", "bytes_zstd3"))])
    inline = "xbuffer inline"
    table("Tuned layout and loop", ("Library", "tuned", "read and write", "send + receive, reused", "new", "raw", "zstd-3"),
          [(lib, what, against(g(loop, "rw"), g(inline, "rw")), against(g(lib, "sr_reuse"), g(inline, "sr_reuse")),
            against(g(lib, "sr_fresh"), g(inline, "sr_fresh")), g(lib, "bytes"), g(lib, "bytes_zstd3"))
           for lib, (loop, what) in TUNED.items()])
    table("XBuffer after the read and write loop, reused buffers", ("Row", "ns", "raw", "zstd-3"),
          [(lib, *(g(lib, name + "_after_rw") for name in ("sr_reuse", "bytes", "bytes_zstd3")))
           for lib in ("xbuffer", "xbuffer checked", inline, inline + " checked")])


if __name__ == "__main__":
    main()
