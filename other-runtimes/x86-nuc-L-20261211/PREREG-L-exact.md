# Preregistration: LTTng-UST identity exactness (session L, 2026-12-11)

Test program: exact/c1test (main.c, tp.c), the libc-bypassing scenarios 1-12 used on 12-04 (one run each, read
after the fact). Each event records LTTng-UST's context (vtid, vpid, procname, vuid) next to the kernel's answer
from system calls (ktid, kpid, kuid, kcomm). Runner exact/run2.sh, as root, libidc and liblttng-ust-fork preloaded.
Three runs per configuration, sequential, after the throughput session and not overlapping it.

Configurations and predicted wrong fields (scenario:field). A prediction holds if all three runs show exactly
these wrong fields (scenario 8, the cold raw-clone thread, may also be missing in Lown, as on 12-04).

| config | env | predicted wrong |
|---|---|---|
| Lown | LTTng-UST's own caches | 4:tid/pid 5:tid/pid 6:tid/pid 7:tid 8:tid (or missing) 9:comm 10:comm 11:comm 12:uid |
| Lcache | IDC_MODE=0 LTTNG_UST_C1_IDC=1 | 4:tid/pid 5:tid/pid 6:tid/pid 7:tid 9:comm 10:comm 11:comm 12:uid |
| Lsys | IDC_MODE=2 LTTNG_UST_C1_IDC=1 | none |
| Lsec | IDC_MODE=1 LTTNG_UST_C1_IDC=1 | none (the raw-clone thread stays uncached, so scenario 7/8 is masked) |
