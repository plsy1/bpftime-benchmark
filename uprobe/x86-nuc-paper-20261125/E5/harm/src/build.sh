#!/usr/bin/env bash
# Build E5-harm (same toolchain and libbpf as E5-real). Run under the measurement lock.
set -euo pipefail
cd "$(dirname "$0")"
LIBBPF_OUT=/home/y/src/bpftime-paper/official-4708f409/example/tracing/sslsniff-paper-s4/.output
VMLINUX_DIR=/home/y/src/bpftime-paper/official-4708f409/third_party/vmlinux/x86
CLANG=${CLANG:-clang-19}
for o in harm_k harm_u; do
	$CLANG -g -O2 -target bpf -D__TARGET_ARCH_x86 -I"$LIBBPF_OUT" -I"$VMLINUX_DIR" -c $o.bpf.c -o $o.bpf.o
done
gcc -O2 -g -Wall -Wextra -I"$LIBBPF_OUT" hrtool.c "$LIBBPF_OUT/libbpf.a" -lelf -lz -o hrtool
javac -d ../w ../w/Spawn.java
sha256sum harm_k.bpf.o harm_u.bpf.o hrtool ../w/Spawn.class ../w/spawn.py *.c *.h >sha256.txt
{ $CLANG --version | head -1; gcc --version | head -1; javac -version 2>&1; } >toolchain.txt
cat sha256.txt
