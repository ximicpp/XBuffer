# Roadmap

Work that is decided but not scheduled. Nothing is on it now.

Big-endian hosts, deferred here on 2026-11-24, are supported as an opt-in extension
([contrib/portable](../contrib/portable/README.md); 32-bit little-endian hosts need no extension): a big-endian host
keeps its images in host order and converts each wire at the boundary, and the wire stays
little-endian. The approach this page planned (one little-endian image on every host, with byte-order
wrapper types in user records) was not taken: it would change how every record is declared on every
host, and no current target needs big-endian peers to read in place. Delta sync, shared deltas and the
publisher work there through the same extension, with little-endian bytes.
