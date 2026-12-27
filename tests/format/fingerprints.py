#!/usr/bin/env python3
"""The fingerprints of the examples in fingerprints.cpp, computed from docs/rewrite/FINGERPRINT.md alone.

usage: fingerprints.py > fingerprints.inc    (what the C++ and C# implementations are compared with)
       fingerprints.py --bytes [NAME...]     (the bytes that go into each hash)

A type is a word for a scalar or a string, or a tuple: (kind, ...) as in the functions below. Sizes and offsets follow
from the natural alignment of every field, so they are checked against the compiler too.
"""
import struct
import sys

SCALARS = {"u8": (1, 1), "u16": (1, 2), "u32": (1, 4), "u64": (1, 8), "i8": (2, 1), "i16": (2, 2), "i32": (2, 4),
           "i64": (2, 8), "f32": (3, 4), "f64": (3, 8), "bool": (4, 1), "char": (5, 1),
           "enum_u8": (6, 1), "enum_u32": (6, 4), "enum_i32": (7, 4)}


def vector(element):
    return "vector", element


def map_of(key, value):
    return "map", key, value


def optional(element):
    return "optional", element


def array(count, element):
    return "array", count, element


def spare(size):
    return "spare", size


def record(old=None, **fields):
    """old: the version before, for XBUFFER_EVOLVES."""
    return "record", fields, old


def layout(kind):
    """Size and alignment."""
    if kind == "string" or kind[0] in ("vector", "map"):
        return 12, 4
    if isinstance(kind, str):
        return SCALARS[kind][1], SCALARS[kind][1]
    if kind[0] == "optional":
        size, align = layout(kind[1])
        return size + align, align
    if kind[0] == "array":
        size, align = layout(kind[2])
        return size * kind[1], align
    if kind[0] == "spare":
        return kind[1], 1
    end, align = 0, 1
    for _, offset, field in placed(kind):
        end, align = offset + layout(field)[0], max(align, layout(field)[1])
    return (end + align - 1) // align * align, align


def placed(kind):
    """Name, offset and type of the fields of a record."""
    end = 0
    for name, field in kind[1].items():
        size, align = layout(field)
        offset = (end + align - 1) // align * align
        yield name, offset, field
        end = offset + size


def text(name):
    return struct.pack("<H", len(name)) + name.encode("ascii")


def number(kind):
    if isinstance(kind, str):
        return 8 if kind == "string" else SCALARS[kind][0]
    return {"vector": 9, "map": 10, "optional": 11, "record": 12, "array": 13}[kind[0]]


def detail(kind):
    if isinstance(kind, str):
        return b""
    if kind[0] in ("vector", "optional"):
        return element(kind[1])
    if kind[0] == "map":
        return element(kind[1]) + element(kind[2])
    if kind[0] == "array":
        return struct.pack("<I", kind[1]) + element(kind[2])
    return fields_of(kind)


def element(kind):
    return struct.pack("<BI", number(kind), layout(kind)[0]) + detail(kind)


def fields_of(kind):
    while kind[2] is not None:
        kind = kind[2]
    out = b""
    for name, offset, field in placed(kind):
        if field[0] != "spare":
            out += text(name) + struct.pack("<BII", number(field), offset, layout(field)[0]) + detail(field)
    return out + struct.pack("<BI", 0, layout(kind)[0])


def fnv1a(data):
    value = 0xcbf29ce484222325
    for byte in data:
        value = (value ^ byte) * 0x100000001b3 % 2**64
    return value


POINT = record(x="f32", y="f32")
CELL = record(x="i32", y="i32", layer="enum_u32")
SPARE1 = record(id="u64", spare=spare(16))
SPARE2 = record(SPARE1, id="u64", level="i32", spare=spare(12))
SPARE3 = record(SPARE2, id="u64", level="i32", wins="u16", losses="u16", spare=spare(8))
ROW1 = record(id="u32", spare=spare(8))
ROW2 = record(ROW1, id="u32", count="u32", spare=spare(4))
HERO = record(id="u32", hp="i32", name="string", skills=vector("u32"))
MARCH = record(target="u64", arrives="u32")
EXAMPLES = {  # C++ type: message name, record
    "Scalars": ("example.Scalars", record(a="u8", b="i16", c="u32", d="i64", e="f32", f="f64", g="bool", h="char")),
    "Signed": ("example.Number", record(value="i32")),
    "Unsigned": ("example.Number", record(value="u32")),
    "Enums": ("example.Enums", record(color="enum_u8", mode="enum_i32")),
    "Padded": ("example.Padded", record(a="u8", b="u32", c="u8")),
    "Text": ("example.Text", record(text="string")),
    "Lists": ("example.Lists", record(ids=vector("u32"), names=vector("string"), rows=vector(vector("i16")))),
    "Nested": ("example.Nested", record(first=POINT, id="u32", second=POINT)),
    "NestedRenamed": ("example.Nested", record(first=POINT, id="u32", second=POINT)),
    "OtherName": ("example.OtherName", record(first=POINT, id="u32", second=POINT)),
    "Maps": ("example.Maps", record(counts=map_of("u32", "i32"), places=map_of("string", POINT),
                                    colors=map_of("enum_u8", vector("u8")))),
    "RecordKey": ("example.RecordKey", record(tiles=map_of(CELL, "u64"))),
    "Optionals": ("example.Optionals", record(level=optional("i32"), place=optional(POINT), title=optional("string"))),
    "Arrays": ("example.Arrays", record(rgb=array(3, "u16"), matrix=array(2, array(2, "f32")), names=array(2, "string"))),
    "Spare1": ("example.Spare", SPARE1),
    "Spare2": ("example.Spare", SPARE2),
    "Spare3": ("example.Spare", SPARE3),
    "Rows1": ("example.Rows", record(rows=vector(ROW1))),
    "Rows2": ("example.Rows", record(rows=vector(ROW2))),
    "Unit": ("game.Unit", record(id="u64", pos=POINT, heroes=vector(HERO), items=map_of("u32", "i32"),
                                 march=optional(MARCH), spare=spare(16))),
}


def main():
    wanted = sys.argv[2:] or EXAMPLES
    if sys.argv[1:2] != ["--bytes"]:
        print("// Written by fingerprints.py: type, size of the record, fingerprint.")
    for example, (message, kind) in EXAMPLES.items():
        data = text(message) + fields_of(kind)
        if sys.argv[1:2] != ["--bytes"]:
            print(f"EXAMPLE({example}, {layout(kind)[0]}, 0x{fnv1a(data):016x})")
        elif example in wanted:
            print(f"{example} {data.hex(' ')}")


if __name__ == "__main__":
    main()
