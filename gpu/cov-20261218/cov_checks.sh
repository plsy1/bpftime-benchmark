#!/bin/bash
# cov_checks.sh: untimed coverage checks (user 12-18: cover compute, memory, irregular access and
# training; hook and count checks first, record-stream timing after the stream fixes). One run each.
cd /home/jetson/src/bpftime-gpu-work/proto/mw
export GPU_BUILD=/home/jetson/src/bpftime-gpu-work/builds/ck-wip
NV() { TMO=${2:-900} bash nv_one.sh $1; }
for c in fts bp fivfs chgs; do for m in orig gm; do TMO=1200 bash nv_one.sh $c icx $m cov-$c-icx-$m; done; done
for c in ftb fivf chg bp; do for m in orig gmw; do TMO=900 bash nv_one.sh $c bsx $m cov-$c-bsx-$m; done; done
for c in fts fivf chg bp; do for v in stock port; do TMO=900 bash neu_one.sh $c gmem_bytes $v cov-$c-gb-$v; echo "cov-$c-gb-$v rc=$? $(tail -1 out/cov-$c-gb-$v/client.log | cut -c1-100)"; done; done
for c in ftb fivf chg bp; do for v in stock port; do E=16777216 TMO=900 bash neu_one.sh $c block_sched $v cov-$c-bs-$v; echo "cov-$c-bs-$v rc=$? $(tail -1 out/cov-$c-bs-$v/client.log | cut -c1-100)"; done; done
for c in fts fivf chg bp; do for it in base th-orig th-port; do SHMMB=2048 TMO=900 bash bpf_one.sh $c $it cov-$c-$it; done; done
for c in ftb fivf chg bp; do for it in krs-orig krs-port; do E=33554432 SHMMB=2048 TMO=900 bash bpf_one.sh $c $it cov-$c-$it; done; done
echo "cov checks done $(date '+%F %T')"
