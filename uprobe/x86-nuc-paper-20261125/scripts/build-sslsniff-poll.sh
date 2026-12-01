#!/usr/bin/env bash
# W (review 12-01): build the stage-4 counting loader with SSLSNIFF_POLL_US support as /sslsniff/sslsniff-s4poll.
# Same BPF object and loader as sslsniff-s4 except sslsniff-poll.c's polling consumer (SSLSNIFF_POLL_US).
# Takes the measurement lock (non-blocking). Appends to sslsniff/sha256.txt; existing binaries untouched.
set -euo pipefail
exec 9>/home/y/src/bpftime-x86-runs/paper-20261124/.measure.lock
flock -n 9 || { echo "refusing: measurement lock held"; exit 3; }
R=/home/y/src/bpftime-x86-runs/paper-20261124
SRC=$R/sslsniff-src
T=/home/y/src/bpftime-paper/official-4708f409/example/tracing
OUT=$R/sslsniff
d=$T/sslsniff-paper-s4poll
[ -e "$OUT/sslsniff-s4poll" ] && { echo "refusing: $OUT/sslsniff-s4poll exists"; exit 2; }
rm -rf "$d"; mkdir -p "$d"
cp "$SRC/Makefile" "$SRC/sslsniff.h" "$SRC/sslsniff.bpf.c" "$d/"
cp "$SRC/sslsniff-poll.c" "$d/sslsniff.c"
make -C "$d" CLANG="${CLANG:-clang-19}" -j8 >"$R/logs/sslsniff/s4poll.log" 2>&1
cp "$d/sslsniff" "$OUT/sslsniff-s4poll"
cmp <(llvm-objdump-19 -d --no-show-raw-insn "$d/.output/sslsniff.bpf.o") "$R/logs/sslsniff/s4.objdump" && echo "BPF object identical to s4"
cp "$OUT/sha256.txt" "$OUT/sha256.txt.pre-s4poll"
(cd "$OUT" && sha256sum sslsniff-s4poll >> sha256.txt)
echo "built s4poll"
