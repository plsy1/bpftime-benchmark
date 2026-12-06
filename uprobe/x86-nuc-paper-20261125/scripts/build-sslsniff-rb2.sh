#!/usr/bin/env bash
# R1 (12-06, reviewer A W1b; s4rb2 = s4rb + explicit drain under BPF_RB_NO_WAKEUP): build the stage-4 counting loader on a BPF ring buffer as /sslsniff/sslsniff-s4rb2.
# sslsniff-rb.bpf.c = sslsniff.bpf.c with the perf event array replaced by a 1 MiB ring buffer and per-CPU loss
# counting; sslsniff-rb.c = sslsniff.c with ring_buffer__new/poll/consume and the loss sum. Measure lock; appends to
# sslsniff/sha256.txt; existing binaries untouched.
set -euo pipefail
exec 9>/home/y/src/bpftime-x86-runs/paper-20261124/.measure.lock
flock -n 9 || { echo "refusing: measurement lock held"; exit 3; }
R=/home/y/src/bpftime-x86-runs/paper-20261124
SRC=$R/sslsniff-src
T=/home/y/src/bpftime-paper/official-4708f409/example/tracing
OUT=$R/sslsniff
d=$T/sslsniff-paper-s4rb2
[ -e "$OUT/sslsniff-s4rb2" ] && { echo "refusing: $OUT/sslsniff-s4rb2 exists"; exit 2; }
rm -rf "$d"; mkdir -p "$d"
cp "$SRC/Makefile" "$SRC/sslsniff.h" "$d/"
cp "$SRC/sslsniff-rb.bpf.c" "$d/sslsniff.bpf.c"
cp "$SRC/sslsniff-rb.c" "$d/sslsniff.c"
make -C "$d" CLANG="${CLANG:-clang-19}" -j8 >"$R/logs/sslsniff/s4rb2.log" 2>&1
cp "$d/sslsniff" "$OUT/sslsniff-s4rb2"
cp "$OUT/sha256.txt" "$OUT/sha256.txt.pre-s4rb2"
(cd "$OUT" && sha256sum sslsniff-s4rb2 >> sha256.txt)
echo "built s4rb2"
