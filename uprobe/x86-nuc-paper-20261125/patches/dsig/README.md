# dsig: probe reads guarded by SIGSEGV/SIGBUS (build Dsigpc)

`dsig.diff` is copied from `/home/y/src/bpftime-x86-runs/paper-20261124/builds/dsigpc/dsig.diff` (12-09). It is the
uncommitted change to `runtime/src/bpf_helper.cpp` that build Dsigpc was made from: `BPFTIME_PROBE_READ_SIGNAL=1`
makes a checked probe read a plain copy guarded by SIGSEGV/SIGBUS handlers, so a bad address is reported by the
kernel's fault delivery instead of being checked up front (paper experiment, not upstream).

Build Dsigpc = commit ffd8e69b (branch ladder/dall-a8888d42, the Dall series) + this diff, built checked ("pc":
ENABLE_PROBE_READ_CHECK=ON, ENABLE_PROBE_WRITE_CHECK=ON; builds/dsigpc/cmake-options.txt). The same change is committed locally as 68aee53e on branch ladder/dsigpc-ffd8e69b and
tagged atc27-submission/dsigpc. Used by K3, BM3 (plans/K3.txt, plans/BM3.txt). The build's binaries stay on the NUC
(builds/dsigpc/, sha256.txt there).
