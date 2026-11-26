#!/usr/bin/env bash
# Build the kernel thread view tools into tools/view/build/:
#   vmlinux.h        BTF of the running kernel (bootstrap bpftool), or $VMLINUX_H
#   libbpf/          static libbpf from this tree's third_party/libbpf (BUILD_STATIC_ONLY)
#   view.bpf.o       clang-19 -target bpf -mcpu=v3 (32-bit cmpxchg / fetch atomics)
#   view.skel.h      bpftool gen skeleton
#   tern_viewd       loader (start/status/stop)
#   view_selftest    S0-S10 and --bench (M0/M1)
#   hookbench        hook costs (M2)
# Standalone: links no Tern code, so it does not change the Dview/Dviewpc runtime builds.
#
# A CPU measurement must never share the machine with a build. The script takes the
# measurement lock itself (non-blocking) and refuses if it is held. Run it directly, not
# under `flock ... ./build.sh`: a second open of the lock file conflicts with the first
# even in one process tree, so a wrapped run would always refuse.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
TERN_ROOT=${TERN_ROOT:-$(cd "$HERE/../.." && pwd)}
LOCK=${MEASURE_LOCK:-/home/y/src/bpftime-x86-runs/paper-20261124/.measure.lock}
BPFTOOL=${BPFTOOL:-/home/y/src/bpftime-x86-runs/paper-20261124/e6/build/bpftool/bootstrap/bpftool}
CLANG=${CLANG:-clang-19}
CC=${CC:-gcc-13}
B="$HERE/build"

if [[ ! -e "$LOCK" ]]; then
	echo "build.sh: measurement lock $LOCK not found; refusing (set MEASURE_LOCK to override)" >&2
	exit 1
fi
# Read-only open: neither creates nor truncates the lock file. Held until the script exits.
exec 9<"$LOCK"
if ! flock -n 9; then
	echo "build.sh: measurement lock $LOCK is held (a measurement is running); refusing to build" >&2
	exit 1
fi

for t in "$CLANG" "$CC" "$BPFTOOL" make; do
	command -v "$t" >/dev/null || { echo "build.sh: $t not found" >&2; exit 1; }
done
mkdir -p "$B"

# BTF of the running kernel (6.12 here: sched_process_exit has one argument). A prepared
# dump of the same kernel can be passed as VMLINUX_H instead.
if [[ ! -s "$B/vmlinux.h" ]]; then
	if [[ -n "${VMLINUX_H:-}" ]]; then
		cp "$VMLINUX_H" "$B/vmlinux.h.tmp"
	else
		"$BPFTOOL" btf dump file /sys/kernel/btf/vmlinux format c >"$B/vmlinux.h.tmp"
	fi
	mv "$B/vmlinux.h.tmp" "$B/vmlinux.h"
fi

# Static libbpf, objects and install tree outside the source directory (the tree stays clean).
# install_uapi_headers: libbpf's own linux/bpf.h, which its headers expect, ahead of the
# system copy.
LIBBPF_SRC="$TERN_ROOT/third_party/libbpf/src"
if [[ ! -f "$B/libbpf/lib/libbpf.a" ]]; then
	make -C "$LIBBPF_SRC" -j"$(nproc)" BUILD_STATIC_ONLY=1 \
		OBJDIR="$B/libbpf/obj" DESTDIR="$B/libbpf" PREFIX= LIBDIR=/lib \
		INCLUDEDIR=/include UAPIDIR=/include \
		install install_uapi_headers
fi

INC=(-I"$B" -I"$B/libbpf/include" -I"$TERN_ROOT/runtime/include")
LIBBPF=("$B/libbpf/lib/libbpf.a" -lelf -lz)
CFLAGS=(-O2 -g -std=gnu11 -Wall -Wextra)

"$CLANG" -g -O2 -target bpf -mcpu=v3 -D__TARGET_ARCH_x86 "${INC[@]}" \
	-c "$HERE/view.bpf.c" -o "$B/view.bpf.o"
"$BPFTOOL" gen skeleton "$B/view.bpf.o" name view_bpf >"$B/view.skel.h.tmp"
mv "$B/view.skel.h.tmp" "$B/view.skel.h"

"$CC" "${CFLAGS[@]}" "${INC[@]}" "$HERE/tern_viewd.c" "${LIBBPF[@]}" -o "$B/tern_viewd"
"$CC" "${CFLAGS[@]}" -pthread "${INC[@]}" "$HERE/view_selftest.c" "${LIBBPF[@]}" \
	-o "$B/view_selftest"
"$CC" "${CFLAGS[@]}" -pthread "$HERE/hookbench.c" -lm -o "$B/hookbench"

# Evidence that the program uses the atomics the protocol relies on (BPF_CMPXCHG and the
# FETCH forms). llvm-objdump-19 prints them as cmpxchg32_32 / atomic_fetch_*.
if command -v llvm-objdump-19 >/dev/null; then
	llvm-objdump-19 -d --no-show-raw-insn "$B/view.bpf.o" >"$B/view.bpf.dis"
	echo "atomics in view.bpf.o:"
	grep -Eo 'cmpxchg[0-9_]*|atomic_fetch_[a-z]+|xchg[0-9_]*|lock \*\(u32 \*\)' "$B/view.bpf.dis" |
		sort | uniq -c || true
fi

(cd "$B" && sha256sum view.bpf.o tern_viewd view_selftest hookbench >sha256.txt)
{
	"$CLANG" --version | head -1
	"$CC" --version | head -1
	ldd --version | head -1
	echo "libbpf $(sed -n 's/^#define LIBBPF_\(MAJOR\|MINOR\)_VERSION //p' \
		"$LIBBPF_SRC/libbpf_version.h" | paste -sd.)"
	uname -r
} >"$B/toolchain.txt"
cat "$B/sha256.txt"
