#!/bin/sh
# Checks a library that a package will carry: the only names it exports are
# xc_*, it needs no C++ run-time library, it has no text relocations, and on
# Android its segments fit 16 KB pages.
set -eu
file=$1
names=$(readelf --dyn-syms -W "$file" | awk '$7 != "UND" && $5 != "LOCAL" && NF >= 8 && $1 != "Num:" { print $8 }' | sed 's/@.*//')
echo "$names" | grep -qx xc_load || { echo "$file does not export xc_load"; exit 1; }
if echo "$names" | grep -v '^xc_'; then echo "$file exports the names above"; exit 1; fi
needed=$(readelf -dW "$file" | grep NEEDED)
if echo "$needed" | grep -E 'c\+\+|gcc_s'; then echo "$file needs the libraries above"; exit 1; fi
if readelf -dW "$file" | grep TEXTREL; then echo "$file has text relocations"; exit 1; fi
if echo "$needed" | grep -q 'libc\.so\]'; then
    pages=$(readelf -lW "$file" | awk '$1 == "LOAD" { print $NF }' | sort -u)
    [ "$pages" = 0x4000 ] || { echo "$file is aligned to $pages"; exit 1; }
fi
echo "$file: $(wc -c < "$file") bytes, $(echo "$names" | wc -l) functions," $(echo "$needed" | sed 's/.*\[\(.*\)\]/\1/')
readelf -VW "$file" | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -n 1
