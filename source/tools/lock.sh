#!/bin/bash
# lock.sh HOST ROM FRAMES [options]: translated code against the interpreter, both must print the same hashes
H=$1; shift; T=$(mktemp -d); $H "$@" -lockA -hash > $T/a & $H "$@" -lockB -hash > $T/b; wait
grep -v -E "fps|ram code" $T/a > $T/c; grep -v -E "fps|ram code" $T/b | diff $T/c - | head -4 && echo "lines $(wc -l < $T/c) compared"
