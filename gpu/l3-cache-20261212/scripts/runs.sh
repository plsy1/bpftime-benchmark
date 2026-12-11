#!/bin/bash
# runs.sh STEP   (RULES-l3.md G2/G3/G4; untimed, one process per item)
# Each run names its cache directory (EXTRAVX=BPFTIME_CUDA_MODULE_CACHE_DIR=...): the user's
# ~/.cache is not touched.
set -u
cd "$(dirname "$0")"
G=$PWD; L=/tmp/claude-2002/-home-jetson-src/548cc3e6-4b28-4a87-b830-6e00c1ee829e/scratchpad/gpu.lock
run() { # pass item cache-dir [extra env...]
  local p=$1 it=$2 dir=$3; shift 3
  PRE=1 LOADOVR=${LOADOVR:-} EXTRAVX="BPFTIME_CUDA_MODULE_CACHE_DIR=$dir $*" timeout -k 30 1500 flock -o $L bash run_l3.sh $p $it
}
case ${1:?step} in
  g23)  # cold A, cold B, warm A, for fsel and fivf (lazy); then cold C, warm C under eager
    for c in fsel fivf; do
      run g23-$c-coldA $c:mo1532-l3 $G/cache/$c-A
      run g23-$c-coldB $c:mo1532-l3 $G/cache/$c-B
      run g23-$c-warmA $c:mo1532-l3 $G/cache/$c-A
      LOADOVR=EAGER run g23-$c-eagercoldC $c:mo1532-l3 $G/cache/$c-C
      LOADOVR=EAGER run g23-$c-eagerwarmC $c:mo1532-l3 $G/cache/$c-C
    done ;;
  g4)   # fivf: a flipped payload byte; a directory open to all; the cache off
    f=$(ls $G/cache/fivf-A/*.cubin); python3 -I -c "import sys; p=sys.argv[1]; b=bytearray(open(p,'rb').read()); b[200]^=1; open(p,'wb').write(bytes(b))" $f
    run g4-flipped fivf:mo1532-l3 $G/cache/fivf-A
    mkdir -p $G/cache/open && chmod 0777 $G/cache/open
    run g4-opendir fivf:mo1532-l3 $G/cache/open
    run g4-off fivf:mo1532-l3 $G/cache/off BPFTIME_CUDA_MODULE_CACHE=0 ;;
esac
